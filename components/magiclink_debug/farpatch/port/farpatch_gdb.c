#include <freertos/FreeRTOS.h>

#include <assert.h>
#include <inttypes.h>
#include <lwip/err.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <lwip/sys.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "magiclink_execution.h"

#include "cortexm.h"
#include "exception.h"
#include "gdb_if.h"
#include "gdb_main_farpatch.h"
#include "gdb_main.h"
#include "gdb_packet.h"
#include "general.h"
#include "morse.h"
#include "platform.h"
#include "rtt.h"
#include "target.h"
#include "target_internal.h"
#include "magiclink_debug.h"
extern void magiclink_debug_backend_state(bool available, bool connected, bool change_epoch);

static SemaphoreHandle_t bmp_core_mutex = NULL;
static StaticSemaphore_t bmp_core_storage;
static volatile int num_clients;
static volatile bool gdb_is_free = true;

uint32_t poll_rtt_ms(void);

void bmp_core_lock(void)
{
	configASSERT(xPortGetCoreID() == MAGICLINK_BMP_CORE);
	configASSERT(bmp_core_mutex);
	while (!xSemaphoreTake(bmp_core_mutex, pdMS_TO_TICKS(300))) {
		ESP_LOGE("gdb", "Failed to take BMP core mutex after 300 ms! Trying again...");
	}
}

void bmp_core_init(void)
{
	if (!bmp_core_mutex)
		bmp_core_mutex = xSemaphoreCreateMutexStatic(&bmp_core_storage);
}

void bmp_core_unlock(void)
{
	if (xSemaphoreGive(bmp_core_mutex) != pdTRUE) {
		ESP_LOGE("gdb", "Failed to give BMP core mutex!");
	}
}

bool verify_magic(struct gdb_wifi_instance *bmp);

gdb_packet_s *gdb_full_packet_buffer(void)
{
	void *ptr = (void *)pvTaskGetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX);
	struct gdb_wifi_instance *instance_ptr = ptr;
	return &instance_ptr->gdb_packet;
}

char *gdb_packet_buffer(void)
{
	void *ptr = (void *)pvTaskGetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX);
	assert(ptr);
	verify_magic(ptr);
	struct gdb_wifi_instance *instance_ptr = ptr;
	return instance_ptr->gdb_packet.data;
}

struct exception **get_innermost_exception(void)
{
	return (struct exception **)pvTaskGetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX);
}

static void gdb_wifi_destroy(struct gdb_wifi_instance *instance)
{
	ESP_LOGI("gdb", "destroy %d", instance->sock);
	num_clients -= 1;

	if (instance->sock != -1) {
		close(instance->sock);
	}
	gdb_is_free = true;
	magiclink_debug_control_release(MAGICLINK_OWNER_GDB, instance->magiclink_owner_id);

	free(instance);
	vTaskDelete(NULL);
}

static void cortexm_vector_disable(target_s *target, uint32_t vectors)
{
	// This function only makes sense for cortex targets
	if (!target || !target_is_cortexm(target)) {
		return;
	}
	uint32_t existing = cortexm_demcr_read(target);
	uint32_t updated = existing & ~vectors;
	if (updated != existing) {
		cortexm_demcr_write(target, updated);
	}
}

static void IRAM_ATTR gdb_wifi_task(void *arg)
{
	struct exception *dummy_pointer = NULL;
	struct exception **current_exception = &dummy_pointer;
	vTaskSetThreadLocalStoragePointer(NULL, EXCEPTION_TLS_INDEX, current_exception); // used for exception handling
	struct gdb_wifi_instance *instance = (struct gdb_wifi_instance *)arg;
	vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, instance); // used for exception handling

	ESP_LOGI("gdb", "Started task %d this:%p", instance->sock, instance);

	int opt = 1;
	setsockopt(instance->sock, IPPROTO_TCP, TCP_NODELAY, (void *)&opt, sizeof(opt));
	opt = 1; /* SO_KEEPALIVE */
	setsockopt(instance->sock, SOL_SOCKET, SO_KEEPALIVE, (void *)&opt, sizeof(opt));
	opt = 15; /* s TCP_KEEPIDLE */
	setsockopt(instance->sock, IPPROTO_TCP, TCP_KEEPIDLE, (void *)&opt, sizeof(opt));
	opt = 5; /* s TCP_KEEPINTVL */
	setsockopt(instance->sock, IPPROTO_TCP, TCP_KEEPINTVL, (void *)&opt, sizeof(opt));
	opt = 3; /* TCP_KEEPCNT */
	setsockopt(instance->sock, IPPROTO_TCP, TCP_KEEPCNT, (void *)&opt, sizeof(opt));
	opt = 1;

	num_clients += 1;

	while (!gdb_is_free) {
		platform_delay(10);
	}
	gdb_is_free = false;
	/* A previous socket may have left the target running. Stop the old
	 * connection's polling state without changing hardware execution; receive
	 * the new client's first packet instead of consuming it as an interrupt. */
	bmp_core_lock();
	gdb_target_running = false;
	bmp_core_unlock();

	target_s *prev_target = cur_target;
	volatile bool core_locked = false;

	while (true) {
		TRY(EXCEPTION_ALL)
		{
			SET_IDLE_STATE(false);
			while (gdb_target_running && cur_target) {
				bmp_core_lock();
				core_locked = true;
				gdb_poll_target();
				core_locked = false;
				bmp_core_unlock();

				// Check again, as `gdb_poll_target()` may
				// alter these variables.
				if (!gdb_target_running || !cur_target) {
					break;
				}
				char c = (char)gdb_if_getchar_to(0);
				if (c == '\x03') {
					bmp_core_lock();
					target_halt_request(cur_target);
					bmp_core_unlock();
				}
				vTaskDelay(pdMS_TO_TICKS(5) ? pdMS_TO_TICKS(5) : 1);
			}

			SET_IDLE_STATE(true);
			const gdb_packet_s *const packet = gdb_packet_receive();
			const bool detach_requested = packet->data[0] == 'D';
			const bool invalidate_epoch = packet->data[0] == 'R' || packet->data[0] == 'r' || packet->data[0] == 'k' ||
				strncmp(packet->data, "vFlashErase:", 12) == 0 || strncmp(packet->data, "vFlashDone", 10) == 0;
			// If port closed and target detached, stay idle
			if (packet->data[0] != '\x04' || cur_target)
				SET_IDLE_STATE(false);
			bmp_core_lock();
			core_locked = true;
			gdb_main(packet);
			core_locked = false;
			bmp_core_unlock();
			if (invalidate_epoch)
				magiclink_debug_backend_state(true, cur_target != NULL, true);
			if (detach_requested) {
				magiclink_debug_backend_state(true, cur_target != NULL, true);
				gdb_wifi_destroy(instance);
				return;
			}
			// If the target changes, re-update the vectors.
			if (cur_target != prev_target) {
				bmp_core_lock();
				core_locked = true;
				uint32_t vectors_to_disable = 0
#if !defined(CONFIG_CATCH_CORE_RESET)
				                              | CORTEXM_DEMCR_VC_CORERESET
#endif
#if !defined(CONFIG_CATCH_CORE_HARDFAULT)
				                              | CORTEXM_DEMCR_VC_HARDERR
#endif
					;
				if (vectors_to_disable) {
					cortexm_vector_disable(cur_target, vectors_to_disable);
				}
				prev_target = cur_target;
				magiclink_debug_backend_state(true, cur_target != NULL, true);
				core_locked = false;
				bmp_core_unlock();
			}
		}
		CATCH()
		{
		case EXCEPTION_NETWORK:
			if (core_locked) { core_locked = false; bmp_core_unlock(); }
			ESP_LOGE("gdb", "network exception -- exiting: %s", exception_frame.msg);
			gdb_wifi_destroy(instance);
			return;
		default:
			if (core_locked) { core_locked = false; bmp_core_unlock(); }
			ESP_LOGE("gdb", "BMP exception %lu: %s", (unsigned long)exception_frame.type, exception_frame.msg ? exception_frame.msg : "unknown");
			gdb_put_packet_error(0xffU);
			morse("TARGET LOST.", 1);
		}
	}
}

static void new_gdb_wifi_instance(int sock)
{
	uint64_t owner_id = (uint64_t)(unsigned)sock + 1;
	if (magiclink_debug_control_acquire(MAGICLINK_OWNER_GDB, owner_id) != ESP_OK) {
		close(sock);
		return;
	}
	char name[CONFIG_FREERTOS_MAX_TASK_NAME_LEN];
	snprintf(name, sizeof(name) - 1, "gdbc fd:%" PRId16, sock);

	struct gdb_wifi_instance *instance = malloc(sizeof(struct gdb_wifi_instance));
	if (!instance) {
		magiclink_debug_control_release(MAGICLINK_OWNER_GDB, owner_id);
		close(sock);
		return;
	}

	memset(instance, 0, sizeof(*instance));
	instance->sock = sock;
	instance->magiclink_owner_id = owner_id;
	instance->magic = 0x55239912;

	// Ensure the wifi task goes on the last available core. This ensures that
	// the GPIO routines end up on the same core every time.
	if (xTaskCreatePinnedToCore(gdb_wifi_task, name, 5000, (void *)instance,
		tskIDLE_PRIORITY + 2, &instance->pid, MAGICLINK_BMP_CORE) != pdPASS) {
		magiclink_debug_control_release(MAGICLINK_OWNER_GDB, owner_id);
		close(sock);
		free(instance);
	}
}

void gdb_net_task(void *arg)
{
	struct sockaddr_in addr;
	int gdb_if_serv;
	int opt;

	bmp_core_init();

	addr.sin_family = AF_INET;
	addr.sin_port = htons(CONFIG_GDB_TCP_PORT);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);

	gdb_if_serv = socket(PF_INET, SOCK_STREAM, 0);
	if (gdb_if_serv < 0) { ESP_LOGE("gdb", "socket failed"); vTaskDelete(NULL); return; }
	opt = 1;
	setsockopt(gdb_if_serv, SOL_SOCKET, SO_REUSEADDR, (void *)&opt, sizeof(opt));
	if (bind(gdb_if_serv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(gdb_if_serv, 1) != 0) {
		ESP_LOGE("gdb", "bind or listen failed");
		close(gdb_if_serv);
		vTaskDelete(NULL);
		return;
	}

	ESP_LOGI("gdb", "Listening on TCP:%d", CONFIG_GDB_TCP_PORT);

	while (1) {
		int s = accept(gdb_if_serv, NULL, NULL);
		if (s > 0) {
			new_gdb_wifi_instance(s);
		}
	}
}

#ifdef CONFIG_RTT_ON_BOOT
const char *target_halt_reason_str[] = {
	"RUNNING", /* Target not halted */
	"ERROR",   /* Failed to read target status */
	"REQUEST",
	"STEPPING",
	"BREAKPOINT",
	"WATCHPOINT",
	"FAULT",
};

void rtt_monitor_task(void *params)
{
	(void)params;
	extern target_controller_s gdb_controller;

	struct gdb_wifi_instance *instance = malloc(sizeof(struct gdb_wifi_instance));
	if (!instance) {
		return;
	}
	memset(instance, 0, sizeof(*instance));
	instance->sock = -1;
	instance->is_shutting_down = true; // Set this to `true` to prevent IO from occurring

	vTaskSetThreadLocalStoragePointer(NULL, GDB_TLS_INDEX, instance); // used for exception handling

	while (true) {
		gdb_is_free = true;
		while (num_clients > 0) {
			platform_delay(700);
			continue;
		}
		gdb_is_free = false;
		TRY(EXCEPTION_ALL)
		{
			// Scan for the target
			if (!cur_target) {
				// TODO: Extend this to JTAG scan as well
				if (!adiv5_swd_scan(0)) {
					platform_delay(200);
					continue;
				}
				cur_target = target_attach_n(1, &gdb_controller);
				if (!cur_target) {
					platform_delay(200);
					continue;
				}
				// If we successfully attached, set the target running
				target_halt_resume(cur_target, false);
				gdb_target_running = true;
			}

			ESP_LOGI("rtt", "monitor attached to target");
			while (cur_target && (num_clients == 0)) {
				/* poll target */
				target_addr_t watch;
				target_halt_reason_e reason = target_halt_poll(cur_target, &watch);
				if (reason) {
					ESP_LOGI("rtt", "target halted: %s", target_halt_reason_str[reason]);
					gdb_target_running = false;
					if (cur_target) {
						target_halt_resume(cur_target, false);
						gdb_target_running = true;
					}
					break;
				}
				poll_rtt(cur_target);
				platform_delay(rtt_min_poll_ms);
			}
			// No target and no clients, delay for a bit
			if (num_clients == 0) {
				platform_delay(200);
			}
		}
		CATCH()
		{
		case EXCEPTION_NETWORK:
			ESP_LOGE("rtt", "network exception in RTT thread: %s", exception_frame.msg);
			target_list_free();
			target_detach(cur_target);
			cur_target = NULL;
			break;
		default:
			ESP_LOGE("rtt", "generic exception in RTT thread: %s", exception_frame.msg);
			target_list_free();
			target_detach(cur_target);
			cur_target = NULL;
			break;
		}
	}
}
#endif /* CONFIG_RTT_ON_BOOT */
