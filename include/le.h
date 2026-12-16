#ifndef LE_H
#define LE_H

#include <stdint.h>

/* Little-endian field access, independent of host byte order and alignment. */

static inline uint16_t le_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t le_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t le_rd64(const uint8_t *p)
{
    return (uint64_t)le_rd32(p) | ((uint64_t)le_rd32(p + 4) << 32);
}

static inline void le_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void le_wr32(uint8_t *p, uint32_t v)
{
    le_wr16(p, (uint16_t)v);
    le_wr16(p + 2, (uint16_t)(v >> 16));
}

static inline void le_wr64(uint8_t *p, uint64_t v)
{
    le_wr32(p, (uint32_t)v);
    le_wr32(p + 4, (uint32_t)(v >> 32));
}

#endif
