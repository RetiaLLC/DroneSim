/* Analog FPV video on 5.8 GHz from the chip's own radio: a still picture as
 * a frequency-modulated carrier with line and field sync. EXPERIMENTAL. See
 * the README: what is measured is the timing, not the signal on the air. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define VIDEO_W 240 /* picture points on a line */
#define VIDEO_H 144 /* picture rows; each is sent on two lines */
#define VIDEO_MHZ_MIN 5740
#define VIDEO_MHZ_MAX 5860
#define VIDEO_DEV_KHZ_MIN 2000
#define VIDEO_DEV_KHZ_MAX 8000
/* 4000: with the swing centred, the DAC's copies of both ends then lie 6 MHz
 * from the centre. At 6000 the sync tip's copy lies 5 MHz out and a receiver
 * reads broad pulses wrongly (measured on 1 Dec 2026, see the README). */
#define VIDEO_DEV_KHZ_DEFAULT 4000

typedef struct {
    uint32_t cycles_x16;   /* CPU cycles for one sample to the DAC, times 16 */
    uint32_t dac_hz;       /* samples a second that follows from it */
    uint32_t active;       /* samples in the picture part of a line */
    uint32_t line_samples; /* samples in a whole picture line */
    uint32_t fields;       /* fields sent */
    uint32_t slips;        /* lines that started late or were left out */
    uint32_t late_max_ns;  /* the latest start of a line */
    uint16_t late_lines[8]; /* the first lines of the frame that were ever late, plus 1; 0: none */
    uint32_t field_us;     /* mean time of a field, in microseconds; 20000 is right */
} video_info_t;

/* Room for the picture, and the built-in test card in it. False without memory. */
bool video_init(void);
/* The picture: VIDEO_W by VIDEO_H bytes, 0 black to 255 white. */
uint8_t *video_picture(void);
void video_test_card(void);
/* After writing a picture into video_picture(): turn its bytes into levels. */
void video_levels(void);

/* The timing alone: the same loop for some fields with the DAC's input left
 * switched away from our samples and the transmitter off. Nothing is sent. */
void video_bench(unsigned fields, video_info_t *out);

/* Send the picture at mhz until stop() says so (asked once in four
 * frames, in the blank lines after a field sync). dev_khz is the swing from sync tip to white. The carrier
 * is off again when this returns. The caller must have the Wi-Fi driver
 * stopped. */
void video_run(unsigned mhz, unsigned dev_khz, bool (*stop)(void), video_info_t *out);
