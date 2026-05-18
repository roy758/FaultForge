#include "protocol.h"

/* ── CRC16-MODBUS ────────────────────────────────────────────── */
uint16_t proto_crc16(const uint8_t *data, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    while (len--) {
        crc ^= (uint16_t)*data++;
        for (int i = 0; i < 8; i++) {
            if (crc & 1U) {
                crc = (crc >> 1) ^ 0xA001U;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/* ── 构建帧 ──────────────────────────────────────────────────── */
int proto_build(proto_frame_type_t type,
                const uint8_t *data, uint8_t data_len,
                uint8_t *out_buf, uint16_t *out_len)
{
    if (data_len > PROTO_MAX_DATA_LEN) return -1;
    if (!out_buf || !out_len)          return -1;

    uint16_t pos   = 0;
    out_buf[pos++] = PROTO_HEADER_B1;
    out_buf[pos++] = PROTO_HEADER_B2;
    out_buf[pos++] = (uint8_t)type;
    out_buf[pos++] = data_len;

    if (data_len > 0U && data != NULL) {
        memcpy(&out_buf[pos], data, data_len);
        pos += data_len;
    }

    /* CRC 覆盖：buf[2..] 即 TYPE(1)+LEN(1)+DATA */
    uint16_t crc   = proto_crc16(&out_buf[2], (uint16_t)(2U + data_len));
    out_buf[pos++] = (uint8_t)(crc & 0xFFU);        /* CRC_L 低字节先 */
    out_buf[pos++] = (uint8_t)((crc >> 8) & 0xFFU); /* CRC_H 高字节后 */

    *out_len = pos;
    return 0;
}

/* ── 解析完整 raw 帧 ─────────────────────────────────────────── */
proto_parse_status_t proto_parse(const uint8_t *raw, uint16_t raw_len,
                                 proto_frame_t *frame)
{
    if (raw_len < PROTO_OVERHEAD)                         return PARSE_ERR_HEADER;
    if (raw[0] != PROTO_HEADER_B1 || raw[1] != PROTO_HEADER_B2)
                                                          return PARSE_ERR_HEADER;

    uint8_t  dlen         = raw[3];
    if (dlen > PROTO_MAX_DATA_LEN)                        return PARSE_ERR_LENGTH;
    if (raw_len < (uint16_t)(PROTO_OVERHEAD + dlen))      return PARSE_ERR_LENGTH;

    uint16_t expected_crc = proto_crc16(&raw[2], (uint16_t)(2U + dlen));
    /* CRC_L 存在 raw[4+dlen]，CRC_H 存在 raw[5+dlen] */
    uint16_t actual_crc   = (uint16_t)raw[4U + dlen] |
                            ((uint16_t)raw[5U + dlen] << 8);
    if (expected_crc != actual_crc)                       return PARSE_ERR_CRC;

    frame->type     = (proto_frame_type_t)raw[2];
    frame->data_len = dlen;
    if (dlen > 0U) {
        memcpy(frame->data, &raw[4], dlen);
    }
    return PARSE_OK;
}

/* ── 状态机解析器 ────────────────────────────────────────────── */
void proto_parser_init(proto_parser_t *parser)
{
    parser->state          = PSTATE_WAIT_H1;
    parser->buf_pos        = 0;
    parser->data_remaining = 0;
}

int proto_parser_feed(proto_parser_t *parser, uint8_t byte,
                      proto_frame_t *frame)
{
    switch (parser->state)
    {
    case PSTATE_WAIT_H1:
        if (byte == PROTO_HEADER_B1) {
            parser->buf_pos        = 0;
            parser->buf[parser->buf_pos++] = byte;
            parser->state = PSTATE_WAIT_H2;
        }
        break;

    case PSTATE_WAIT_H2:
        if (byte == PROTO_HEADER_B2) {
            parser->buf[parser->buf_pos++] = byte;
            parser->state = PSTATE_WAIT_TYPE;
        } else {
            proto_parser_init(parser);
            /* 当前字节可能是新帧的 H1 */
            if (byte == PROTO_HEADER_B1) {
                parser->buf[parser->buf_pos++] = byte;
                parser->state = PSTATE_WAIT_H2;
            }
        }
        break;

    case PSTATE_WAIT_TYPE:
        parser->buf[parser->buf_pos++] = byte;
        parser->state = PSTATE_WAIT_LEN;
        break;

    case PSTATE_WAIT_LEN:
        if (byte > PROTO_MAX_DATA_LEN) {
            proto_parser_init(parser); /* 长度非法，丢弃 */
        } else {
            parser->buf[parser->buf_pos++] = byte;
            parser->data_remaining         = byte;
            parser->state = (byte == 0U) ? PSTATE_WAIT_CRC_L : PSTATE_WAIT_DATA;
        }
        break;

    case PSTATE_WAIT_DATA:
        parser->buf[parser->buf_pos++] = byte;
        parser->data_remaining--;
        if (parser->data_remaining == 0U) {
            parser->state = PSTATE_WAIT_CRC_L;
        }
        break;

    case PSTATE_WAIT_CRC_L:
        parser->buf[parser->buf_pos++] = byte;
        parser->state = PSTATE_WAIT_CRC_H;
        break;

    case PSTATE_WAIT_CRC_H:
        parser->buf[parser->buf_pos++] = byte;
        {
            proto_parse_status_t st = proto_parse(
                parser->buf, parser->buf_pos, frame);
            proto_parser_init(parser);
            return (st == PARSE_OK) ? 1 : 0;
        }

    default:
        proto_parser_init(parser);
        break;
    }
    return 0;
}
