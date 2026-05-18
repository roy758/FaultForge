#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>
#include <string.h>

/* ── 帧格式
 * [0xAA][0x55][TYPE][LEN][DATA 0..200][CRC_L][CRC_H]
 *   CRC16-MODBUS 覆盖：TYPE + LEN + DATA
 */
#define PROTO_HEADER_B1       0xAAU
#define PROTO_HEADER_B2       0x55U
#define PROTO_MAX_DATA_LEN    200U
#define PROTO_OVERHEAD        6U
#define PROTO_MAX_FRAME_LEN   (PROTO_OVERHEAD + PROTO_MAX_DATA_LEN)

typedef enum {
    FRAME_HEARTBEAT  = 0x01,
    FRAME_DATA_UP    = 0x02,
    FRAME_CMD_DOWN   = 0x03,
    FRAME_ACK        = 0x04,
    FRAME_STATUS_REQ = 0x05,
    FRAME_STATUS_RSP = 0x06,
} proto_frame_type_t;

typedef enum {
    PARSE_OK = 0,
    PARSE_ERR_HEADER,
    PARSE_ERR_LENGTH,
    PARSE_ERR_CRC,
} proto_parse_status_t;

typedef struct {
    proto_frame_type_t type;
    uint8_t            data_len;
    uint8_t            data[PROTO_MAX_DATA_LEN];
} proto_frame_t;

typedef struct __attribute__((packed)) {
    uint8_t  device_id;
    uint32_t seq;
    uint32_t uptime_s;
} proto_heartbeat_payload_t;

typedef struct __attribute__((packed)) {
    uint8_t  acked_type;
    uint32_t acked_seq;
    uint8_t  status;
} proto_ack_payload_t;

typedef enum {
    PSTATE_WAIT_H1 = 0,
    PSTATE_WAIT_H2,
    PSTATE_WAIT_TYPE,
    PSTATE_WAIT_LEN,
    PSTATE_WAIT_DATA,
    PSTATE_WAIT_CRC_L,
    PSTATE_WAIT_CRC_H,
} proto_parser_state_t;

typedef struct {
    proto_parser_state_t state;
    uint8_t              buf[PROTO_MAX_FRAME_LEN];
    uint16_t             buf_pos;
    uint8_t              data_remaining;
} proto_parser_t;

uint16_t             proto_crc16(const uint8_t *data, uint16_t len);
int                  proto_build(proto_frame_type_t type,
                                  const uint8_t *data, uint8_t data_len,
                                  uint8_t *out_buf, uint16_t *out_len);
proto_parse_status_t proto_parse(const uint8_t *raw, uint16_t raw_len,
                                  proto_frame_t *frame);
void                 proto_parser_init(proto_parser_t *parser);
int                  proto_parser_feed(proto_parser_t *parser, uint8_t byte,
                                       proto_frame_t *frame);

#endif /* PROTOCOL_H */
