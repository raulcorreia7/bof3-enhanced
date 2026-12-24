#include "engine+sound+xa+xa.c"

void (*XaSyncCallback(void))(unsigned char, unsigned char*)
{
    return (void (*)(unsigned char, unsigned char*))(void (*)(void))SND_XASetSyncResult;
}
