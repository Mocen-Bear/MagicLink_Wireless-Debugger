/* Compat shim: ESP-IDF 6.1's esp32s3.rom.ld omits the ROM data slot
 * `Basic11BGSched_ptr` that libpp.a(wdev.o) initializes in wdev_data_init.
 * All sibling slots (BasicOFDMSched_ptr, rc11BSchedTbl_ptr, ...) live in
 * ROM .bss.interface.rom_pp, which is not part of the link image, so a
 * normal RAM definition is a safe drop-in for this ROM interface slot.
 */
void *Basic11BGSched_ptr;
