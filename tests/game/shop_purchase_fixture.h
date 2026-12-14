#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct ShopPurchaseState
    {
        uint32_t zenny;
        unsigned herbs;
    } ShopPurchaseState;

    uint8_t ShopFixtureBuyPhase(void);
    void ShopFixtureSetZenny(uint32_t zenny);
    ShopPurchaseState ShopFixtureReadPurchase(void);
    size_t ShopFixtureBuildSave(uint8_t* file, size_t capacity);
    bool ShopFixtureReadSavedPurchase(const uint8_t* file, size_t size, ShopPurchaseState* state);

#ifdef __cplusplus
}
#endif
