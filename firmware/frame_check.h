/* Is a received FlexRay frame valid? Header CRC and frame CRC, written from the FlexRay protocol and tested against a recording.
 *
 * raw is the frame as on the wire: 5 bytes of header, the payload, 3 bytes of frame CRC. The CRC also covers the header, so it is
 * not 0 for a frame without payload. */
#ifndef FRAME_CHECK_H
#define FRAME_CHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FC_CHANNEL_A 0xFEDCBAu /* start value of the frame CRC */
#define FC_CHANNEL_B 0xABCDEFu

enum { FC_HEADER = 5, FC_TRAILER = 3, FC_LONGEST = FC_HEADER + 254 + FC_TRAILER };

typedef struct {
    uint16_t id;    /* 1 to 2047 */
    uint8_t cycle;  /* 0 to 63 */
    uint8_t words;  /* payload length in 16-bit words */
    bool null_frame; /* the sender had no new data. Still a valid frame */
    uint32_t crc;
} fc_frame;

uint16_t fc_header_crc(const uint8_t *raw);
uint32_t fc_frame_crc(const uint8_t *raw, size_t length, uint32_t start);

/* True if length, ID, header CRC and frame CRC are right. Only then *frame is filled in. */
bool fc_valid(const uint8_t *raw, size_t length, uint32_t start, fc_frame *frame);

#endif
