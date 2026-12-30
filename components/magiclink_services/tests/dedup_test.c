#include "magiclink_dedup.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    magiclink_dedup_t c;
    magiclink_dedup_entry_t *e, *p;
    uint8_t a[32] = {1}, b[32] = {2};
    magiclink_dedup_init(&c);
    assert(magiclink_dedup_reserve(&c,"conn","id",a,0,&e)==MAGICLINK_DEDUP_NEW);
    assert(magiclink_dedup_reserve(&c,"conn","id",a,1,&p)==MAGICLINK_DEDUP_IN_FLIGHT && p==e);
    assert(magiclink_dedup_reserve(&c,"conn","id",b,1,&p)==MAGICLINK_DEDUP_CONFLICT);
    assert(!magiclink_dedup_complete(e,200,"x",MAGICLINK_DEDUP_RESPONSE_MAX+1,2));
    assert(magiclink_dedup_complete(e,201,"{}",2,2));
    assert(magiclink_dedup_reserve(&c,"conn","id",a,3,&p)==MAGICLINK_DEDUP_REPLAY);
    assert(p->status==201 && p->response_len==2 && !memcmp(p->response,"{}",2));
    assert(magiclink_dedup_reserve(&c,"conn","id",a,60002,&p)==MAGICLINK_DEDUP_NEW);
    magiclink_dedup_close(&c,"conn");
    assert(p->in_flight && p->closed);
    assert(magiclink_dedup_complete(p,200,NULL,0,60003));
    assert(magiclink_dedup_reserve(&c,"newconn","id",a,60003,&p)==MAGICLINK_DEDUP_NEW);
    for (int i=0;i<7;i++) { char id[8]; snprintf(id,sizeof(id),"%d",i); assert(magiclink_dedup_reserve(&c,"newconn",id,a,60003,&e)==MAGICLINK_DEDUP_NEW); }
    assert(magiclink_dedup_reserve(&c,"newconn","extra",a,999999,&e)==MAGICLINK_DEDUP_FULL);
    magiclink_dedup_close(&c,"newconn");
    assert(magiclink_dedup_reserve(&c,"other","extra",a,999999,&e)==MAGICLINK_DEDUP_FULL);
    assert(magiclink_dedup_complete(p,200,NULL,0,999999));
    assert(magiclink_dedup_reserve(&c,"other","extra",a,999999,&e)==MAGICLINK_DEDUP_NEW);
    assert(magiclink_dedup_reserve(&c,"","id",a,0,&e)==MAGICLINK_DEDUP_INVALID);
    puts("dedup tests passed");
    return 0;
}
