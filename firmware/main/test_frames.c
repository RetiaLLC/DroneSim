/* SPDX-License-Identifier: Apache-2.0 */
#include <stdbool.h>
#include <string.h>
#include "test_frames.h"
void test_uas(ODID_UAS_Data *u) {
    odid_initUasData(u);
    u->BasicIDValid[0]=1;
    u->BasicID[0].IDType=ODID_IDTYPE_SERIAL_NUMBER;
    u->BasicID[0].UAType=ODID_UATYPE_HELICOPTER_OR_MULTIROTOR;
    strcpy(u->BasicID[0].UASID,TEST_ID);
    u->LocationValid=1; /* No position claimed: protocol's unknown-position sentinel. */
    u->Location.Status=ODID_STATUS_GROUND;
    u->SelfIDValid=1;
    strcpy(u->SelfID.Desc,"LAB TEST - SYNTHETIC");
}
int test_wifi(const char *mode,int channel,uint8_t counter,const uint8_t mac[6],uint8_t *buf,size_t size) {
    if(!strcmp(mode,"wifi_link_lab")) {
        /* Two locally administered bench addresses, not a real DJI OUI. A named
         * AP plus synthetic frames in both directions exercises the learned-SSID
         * path. This is not an association or a real drone/control protocol. */
        if(size<96)return -1;
        uint8_t peer[6];memcpy(peer,mac,6);peer[5]^=0x40;
        memset(buf,0,96);bool beacon=counter%5==0,reverse=(counter&1)!=0;
        buf[0]=beacon?0x80:0x08;buf[1]=beacon?0:reverse?1:2;
        memcpy(buf+4,beacon?(const uint8_t*)"\xff\xff\xff\xff\xff\xff":reverse?mac:peer,6);
        memcpy(buf+10,beacon?mac:reverse?peer:mac,6);memcpy(buf+16,mac,6);
        buf[22]=(counter&15)<<4;buf[23]=counter>>4;
        if(beacon){
            buf[32]=100;buf[34]=1;
            const char *ssid="DJI-C5-LAB-TEST";size_t len=strlen(ssid);
            buf[36]=0;buf[37]=len;memcpy(buf+38,ssid,len);
            size_t n=38+len;buf[n++]=1;buf[n++]=1;buf[n++]=0x8c;buf[n++]=3;buf[n++]=1;buf[n++]=channel;return n;
        }
        /* Experimental EtherType + labelled synthetic payload, no command data. */
        memcpy(buf+24,"\xaa\xaa\x03\x00\x00\x00\x88\xb5",8);
        const char *payload="LAB TEST - SYNTHETIC";memcpy(buf+32,payload,strlen(payload));return 32+strlen(payload);
    }
    ODID_UAS_Data u; test_uas(&u);
    if(!strcmp(mode,"wifi_nan")) return odid_wifi_build_message_pack_nan_action_frame(&u,(const char*)mac,counter,buf,size);
    if(!strcmp(mode,"french")) {
        FRDID_UAS_Data f={.Identifier="C5-LAB-TEST-0001",.Latitude=0,.Longitude=0,
            .Altitude=-1000,.Height=-1000,.HorizontalSpeed=255,.TrueCourse=361};
        return frdid_wifi_build_beacon_frame(&f,(const char*)mac,"C5-LAB-TEST",11,200,buf,size);
    }
    int n=odid_wifi_build_message_pack_beacon_frame(&u,(const char*)mac,"C5-LAB-TEST",11,200,counter,buf,size);
    /* Add a DS channel IE so packet captures explicitly expose the selected test channel. */
    if(n>0 && size>=(size_t)n+3) {buf[n++]=3; buf[n++]=1; buf[n++]=channel;}
    return n;
}
int test_ble(bool legacy,uint8_t counter,uint8_t *buf,size_t size) {
    ODID_UAS_Data u; test_uas(&u);
    if(size<31) return -1;
    /* Service data AD: UUID 0xFFFA, application 0x0D, counter, ODID data. */
    buf[1]=0x16; buf[2]=0xfa; buf[3]=0xff; buf[4]=0x0d; buf[5]=counter;
    int n;
    if(legacy) {
        ODID_BasicID_encoded id;
        if(encodeBasicIDMessage(&id,&u.BasicID[0])!=ODID_SUCCESS) return -1;
        memcpy(buf+6,&id,25); n=25;
    } else {
        n=odid_message_build_pack(&u,buf+6,size-6);
        if(n<0 || n>250) return -1;
    }
    buf[0]=n+5; return n+6;
}
