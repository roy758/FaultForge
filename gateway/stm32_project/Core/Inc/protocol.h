#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>
#include <string.h>

/* ── 帧格式常量 ─────────────────────────────────────────────────
 * [0xAA][0x55][TYPE][LEN][DATA 0..200][CRC_L][CRC_H]
 *   CRC16-MODBUS 覆盖范围：TYPE + LEN + DATA
 * ──────────────────────────────────────────────────────────────*/
#define PROTO_HEADER_B1       0xAAU
#define PROTO_HEADER_B2       0x55U
#define PROTO_MAX_DATA_LEN    200U
#define PROTO_OVERHEAD        6U    /* header(2)+type(1)+len(1)+crc(2) */
#define PROTO_MAX_FRAME_LEN   (PROTO_OVERHEAD + PROTO_MAX_DATA_LEN)

/* ── 帧类型枚举 ─────────────────────────────────────────────── */
typedef enum {
    FRAME_HEARTBEAT   = 0x01,  /* 双向：链路检测心跳            */
    FRAME_DATA_UP     = 0x02,  /* STM32 → ESP32：传感器数据     */
    FRAME_CMD_DOWN    = 0x03,  /* ESP32 → STM32：控制指令       */
    FRAME_ACK         = 0x04,  /* 双向：确认应答                */
    FRAME_STATUS_REQ  = 0x05,  /* ESP32 → STM32：状态查询       */
    FRAME_STATUS_RSP  = 0x06,  /* STM32 → ESP32：状态响应       */
} proto_frame_type_t;

/* ── 解析结果码 ─────────────────────────────────────────────── */
typedef enum {
    PARSE_OK         = 0,
    PARSE_ERR_HEADER,   /* 帧头不匹配       */
    PARSE_ERR_LENGTH,   /* 长度字段非法     */
    PARSE_ERR_CRC,      /* CRC 校验失败     */
} proto_parse_status_t;

/* ── 解码后的帧结构 ─────────────────────────────────────────── */
typedef struct {
    proto_frame_type_t type;
    uint8_t            data_len;
    uint8_t            data[PROTO_MAX_DATA_LEN];
} proto_frame_t;

/* ── 心跳帧 Payload（9 字节）───────────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t  device_id;   /* 设备标识，ESP32=0x01，STM32=0x02  */
    uint32_t seq;         /* 帧序号，little-endian              */
    uint32_t uptime_s;    /* 运行秒数，little-endian            */
} proto_heartbeat_payload_t;

/* ── 应答帧 Payload（6 字节）───────────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t  acked_type;  /* 被应答的帧类型                    */
    uint32_t acked_seq;   /* 被应答的序号，little-endian        */
    uint8_t  status;      /* 0=成功                            */
} proto_ack_payload_t;

/* ── 字节流状态机解析器 ─────────────────────────────────────── */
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

/* ── 函数声明 ───────────────────────────────────────────────── */

/* CRC16-MODBUS 计算 */
uint16_t proto_crc16(const uint8_t *data, uint16_t len);

/* 构建帧：type + data/data_len → out_buf，写入 *out_len 字节
 * 返回 0 成功，-1 参数错误 */
int proto_build(proto_frame_type_t type,
                const uint8_t *data, uint8_t data_len,
                uint8_t *out_buf, uint16_t *out_len);

/* 解析完整 raw 字节数组 → frame
 * raw 必须以 0xAA 0x55 开头，长度 >= 6+data_len */
proto_parse_status_t proto_parse(const uint8_t *raw, uint16_t raw_len,
                                 proto_frame_t *frame);

/* 状态机解析器初始化 */
void proto_parser_init(proto_parser_t *parser);

/* 逐字节喂入解析器；收到完整且合法的帧时返回 1，frame 被填充
 * 其余情况返回 0（包括 CRC 错误，错误帧会被静默丢弃并重置） */
int proto_parser_feed(proto_parser_t *parser, uint8_t byte,
                      proto_frame_t *frame);

#endif /* PROTOCOL_H */
