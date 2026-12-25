/* FlexRay frame check. See frame_check.h. */
#include "frame_check.h"

/* Header CRC: 11 bits, polynomial 0x385, start 0x01A, over the 20 bits sync, startup, ID and payload length. */
uint16_t fc_header_crc(const uint8_t *raw)
{
    uint32_t bits = ((uint32_t)raw[0] << 16 | (uint32_t)raw[1] << 8 | raw[2]) >> 1 & 0xFFFFFu;
    uint32_t crc = 0x01A;
    for (int i = 19; i >= 0; i--) {
        uint32_t out = (crc >> 10 ^ bits >> i) & 1u;
        crc = crc << 1 & 0x7FFu;
        if (out)
            crc ^= 0x385u;
    }
    return (uint16_t)crc;
}

/* Frame CRC: 24 bits, polynomial 0x5D6DCB, four bits at a time. STEP[i] is the polynomial applied to i. */
uint32_t fc_frame_crc(const uint8_t *raw, size_t length, uint32_t start)
{
    static const uint32_t STEP[16] = {
        0x000000, 0x5D6DCB, 0xBADB96, 0xE7B65D, 0x28DAE7, 0x75B72C, 0x920171, 0xCF6CBA,
        0x51B5CE, 0x0CD805, 0xEB6E58, 0xB60393, 0x796F29, 0x2402E2, 0xC3B4BF, 0x9ED974,
    };
    uint32_t crc = start;
    for (size_t i = 0; i < length; i++) {
        crc = (crc << 4 & 0xFFFFFFu) ^ STEP[(crc >> 20 ^ raw[i] >> 4) & 15u];
        crc = (crc << 4 & 0xFFFFFFu) ^ STEP[(crc >> 20 ^ raw[i]) & 15u];
    }
    return crc;
}

bool fc_valid(const uint8_t *raw, size_t length, uint32_t start, fc_frame *frame)
{
    if (length < FC_HEADER + FC_TRAILER)
        return false;
    const uint32_t words = raw[2] >> 1;
    const uint32_t id = (raw[0] & 7u) << 8 | raw[1];
    const uint32_t header_crc = (raw[2] & 1u) << 10 | (uint32_t)raw[3] << 2 | raw[4] >> 6;
    if (id == 0 || length != FC_HEADER + 2 * words + FC_TRAILER || header_crc != fc_header_crc(raw))
        return false;
    const uint8_t *end = raw + length - FC_TRAILER;
    const uint32_t crc = (uint32_t)end[0] << 16 | (uint32_t)end[1] << 8 | end[2];
    if (crc != fc_frame_crc(raw, length - FC_TRAILER, start))
        return false;
    frame->id = (uint16_t)id;
    frame->cycle = raw[4] & 63u;
    frame->words = (uint8_t)words;
    frame->null_frame = !(raw[0] & 0x20u);
    frame->crc = crc;
    return true;
}
