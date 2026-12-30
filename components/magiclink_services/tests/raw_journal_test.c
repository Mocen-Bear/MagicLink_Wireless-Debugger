#include "magiclink_raw_journal.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    magiclink_raw_journal_t j; uint8_t id[32]={0}, other[32]={1}; unsigned writes=0;
    magiclink_raw_journal_init(&j);
    assert(magiclink_raw_reserve(&j,0,id)==MAGICLINK_RAW_NEW); writes++;
    assert(magiclink_raw_reserve(&j,0,id)==MAGICLINK_RAW_DUPLICATE);
    assert(magiclink_raw_reserve(&j,0,other)==MAGICLINK_RAW_BUSY);
    magiclink_raw_finish(&j,true);
    assert(magiclink_raw_reserve(&j,0,id)==MAGICLINK_RAW_DUPLICATE);
    assert(magiclink_raw_reserve(&j,0,other)==MAGICLINK_RAW_OUT_OF_ORDER);
    assert(magiclink_raw_reserve(&j,1,other)==MAGICLINK_RAW_NEW); writes++;
    magiclink_raw_finish(&j,false);
    assert(magiclink_raw_reserve(&j,1,other)==MAGICLINK_RAW_FAILED);
    assert(magiclink_raw_reserve(&j,1,id)==MAGICLINK_RAW_FAILED);
    assert(writes==2);
    magiclink_raw_journal_init(&j);
    for (size_t i=0;i<32;i++) { id[0]=(uint8_t)i; assert(magiclink_raw_reserve(&j,i,id)==MAGICLINK_RAW_NEW); magiclink_raw_finish(&j,true); }
    id[0]=32; assert(magiclink_raw_reserve(&j,32,id)==MAGICLINK_RAW_FULL);
    puts("raw journal tests passed"); return 0;
}
