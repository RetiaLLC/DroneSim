/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include "opendroneid.h"
#define TEST_ID "C5-LAB-TEST-0001"
void test_uas(ODID_UAS_Data *u);
int test_wifi(const char *mode,int channel,uint8_t counter,const uint8_t mac[6],uint8_t *buf,size_t size);
int test_ble(bool legacy,uint8_t counter,uint8_t *buf,size_t size);
