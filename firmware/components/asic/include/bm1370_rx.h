#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { BM1370_RX_SIZE = 11 };
bool bm1370_read_result(uint8_t frame[BM1370_RX_SIZE], uint64_t *timestamp);
