#include <switch.h>
#include "module.h"
#include "log.h"

/* NP commerce bring-up: LittleBigPlanet initializes the commerce system
 * during boot and imports the full product/catalog surface, but the store
 * backend does not exist offline. Library NID 0x40120DC3 per vitasdk
 * db/360. Init/Term succeed; the session/product/catalog functions below
 * are presence stubs so no import resolves to a missing-NID abort - each
 * returns success and, where the game would consume an output struct,
 * leaves the caller-provided storage untouched (zeroed game-side). */

EXPORT(SceNpCommerce2,0xC73F209A,int,sceNpCommerce2Init,void)
{
    LOG("sceNpCommerce2Init");
    return 0;
}

EXPORT(SceNpCommerce2,0xB99958AE,int,sceNpCommerce2Term,void)
{
    LOG("sceNpCommerce2Term");
    return 0;
}

EXPORT(SceNpCommerce2,0x123E55F4,int,sceNpCommerce2CreateCtx,unsigned int commId,unsigned int commPassphraseLen,const void *commPassphrase,unsigned int *ctxId)
{
    LOG("sceNpCommerce2CreateCtx commId=0x%x (offline)",commId);
    if(ctxId)*ctxId=1;
    return 0;
}

EXPORT(SceNpCommerce2,0x6CD27BD0,int,sceNpCommerce2DestroyCtx,unsigned int ctxId)
{
    LOG("sceNpCommerce2DestroyCtx ctxId=%u",ctxId);
    return 0;
}

EXPORT(SceNpCommerce2,0xBBDDF866,int,sceNpCommerce2CreateSessionStart,unsigned int ctxId,unsigned int reqId)
{
    LOG("sceNpCommerce2CreateSessionStart ctx=%u req=%u",ctxId,reqId);
    return 0;
}

EXPORT(SceNpCommerce2,0xAEE8D3DF,int,sceNpCommerce2CreateSessionGetResult,unsigned int ctxId,unsigned int reqId,unsigned int *result)
{
    LOG("sceNpCommerce2CreateSessionGetResult ctx=%u -> store unavailable",ctxId);
    if(result)*result=(int)0x8054100d; /* store/session unreachable */
    return 0;
}

EXPORT(SceNpCommerce2,0xF6F23623,int,sceNpCommerce2GetSessionInfo,unsigned int ctxId,void *info,unsigned int size)
{
    LOG("sceNpCommerce2GetSessionInfo ctx=%u",ctxId);
    return 0;
}

EXPORT(SceNpCommerce2,0xFDB39774,int,sceNpCommerce2CreateSessionCreateReq,unsigned int ctxId,unsigned int *reqId)
{
    LOG("sceNpCommerce2CreateSessionCreateReq ctx=%u",ctxId);
    if(reqId)*reqId=1;
    return 0;
}

EXPORT(SceNpCommerce2,0xB0AFF6C9,int,sceNpCommerce2GetProductInfoCreateReq,unsigned int ctxId,unsigned int *reqId)
{
    if(reqId)*reqId=2;
    return 0;
}

EXPORT(SceNpCommerce2,0xC594ADC2,int,sceNpCommerce2GetProductInfoStart,unsigned int reqId,const void *npId,const void *productIds,unsigned int count)
{
    LOG("sceNpCommerce2GetProductInfoStart req=%u count=%u (offline)",reqId,count);
    return 0;
}

EXPORT(SceNpCommerce2,0x363922BA,int,sceNpCommerce2GetProductInfoGetResult,unsigned int reqId,unsigned int *result)
{
    if(result)*result=(int)0x8054100d;
    return 0;
}

EXPORT(SceNpCommerce2,0x118E1C5E,int,sceNpCommerce2InitGetProductInfoResult,unsigned int reqId,void *result)
{
    LOG("sceNpCommerce2InitGetProductInfoResult req=%u",reqId);
    return 0;
}

EXPORT(SceNpCommerce2,0xADF3BD5B,int,sceNpCommerce2DestroyGetProductInfoResult,unsigned int reqId)
{
    return 0;
}

EXPORT(SceNpCommerce2,0xA308B496,int,sceNpCommerce2GetGameProductInfo,const void *productInfo,void *gameProductInfo)
{
    return 0;
}

EXPORT(SceNpCommerce2,0x3B7C81A5,int,sceNpCommerce2GetGameSkuInfoFromGameProductInfo,const void *gameProductInfo,unsigned int index,void *skuInfo)
{
    return 0;
}

EXPORT(SceNpCommerce2,0xE81B8BAD,int,sceNpCommerce2GetProductInfoListCreateReq,unsigned int ctxId,unsigned int *reqId)
{
    if(reqId)*reqId=3;
    return 0;
}

EXPORT(SceNpCommerce2,0x18BDC4BD,int,sceNpCommerce2GetProductInfoListStart,unsigned int reqId,const void *productIds,unsigned int count)
{
    LOG("sceNpCommerce2GetProductInfoListStart req=%u count=%u (offline)",reqId,count);
    return 0;
}

EXPORT(SceNpCommerce2,0x4DFBCDD6,int,sceNpCommerce2GetProductInfoListGetResult,unsigned int reqId,unsigned int *result)
{
    if(result)*result=(int)0x8054100d;
    return 0;
}

EXPORT(SceNpCommerce2,0x29186E27,int,sceNpCommerce2InitGetProductInfoListResult,unsigned int reqId,void *result,unsigned int count)
{
    LOG("sceNpCommerce2InitGetProductInfoListResult req=%u",reqId);
    return 0;
}

EXPORT(SceNpCommerce2,0x24D3FE34,int,sceNpCommerce2DestroyGetProductInfoListResult,unsigned int reqId)
{
    return 0;
}

EXPORT(SceNpCommerce2,0x0550C016,int,sceNpCommerce2GetGameProductInfoFromGetProductInfoListResult,const void *listResult,unsigned int index,void *gameProductInfo)
{
    return 0;
}

EXPORT(SceNpCommerce2,0xA4464754,int,sceNpCommerce2DestroyReq,unsigned int reqId)
{
    LOG("sceNpCommerce2DestroyReq req=%u",reqId);
    return 0;
}

EXPORT(SceNpCommerce2,0xE7486A60,int,sceNpCommerce2AbortReq,unsigned int reqId)
{
    LOG("sceNpCommerce2AbortReq req=%u",reqId);
    return 0;
}

EXPORT(SceNpCommerce2,0x7132EAA5,int,sceNpCommerce2StartEmptyStoreCheck,unsigned int ctxId)
{
    LOG("sceNpCommerce2StartEmptyStoreCheck ctx=%u -> empty",ctxId);
    return 0;
}

EXPORT(SceNpCommerce2,0x84E56A6D,int,sceNpCommerce2ShowPsStoreIcon,unsigned int ctxId)
{
    LOG("sceNpCommerce2ShowPsStoreIcon (no store UI)");
    return 0;
}

EXPORT(SceNpCommerce2,0xFFC8B18B,int,sceNpCommerce2HidePsStoreIcon,unsigned int ctxId)
{
    return 0;
}

DECLARE_LIBRARY(SceNpCommerce2,0x40120DC3);
