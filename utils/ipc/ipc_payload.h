// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file ipc_payload.h
 * @brief A-IPC 类型化 payload 编解码入口（全树唯一实现）。
 *
 * 对端进程收发的负载不再退化为裸字节：每个负载在协议层带显式类型。
 * JSON-RPC 走线上兼容路径（不加帧头，类型由发送方 API 约定、接收方
 * 按首个有效字符归类），其余类型使用自描述帧：
 *
 *   magic0('A') magic1('P') version(1) type_hi type_lo len[4] payload
 *
 * 帧头共 9 字节，多字节字段小端序。解码不分配内存，返回指向输入缓冲区
 * 内部的负载切片，调用方须保持 @p buf 生命周期。
 */

#ifndef AIRY_RT_IPC_PAYLOAD_H
#define AIRY_RT_IPC_PAYLOAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** payload 类型标识（线上 u16）。 */
typedef enum airy_ipc_payload_type {
    AIRY_IPC_PT_UNKNOWN = 0x0000, /**< 未分类，仅用于编码拒绝/解码兜底 */
    AIRY_IPC_PT_JSONRPC = 0x0001, /**< JSON-RPC 2.0 请求/响应正文 */
    AIRY_IPC_PT_TEXT = 0x0002,    /**< 纯文本/日志行 */
    AIRY_IPC_PT_BINARY = 0x0003,  /**< 二进制业务负载 */
    AIRY_IPC_PT_CONTROL = 0x0004, /**< 生命周期/控制信令 */
    AIRY_IPC_PT_STATUS = 0x0005   /**< 健康/心跳状态快照 */
} airy_ipc_payload_type_t;

#define AIRY_IPC_PT_MAGIC0 0x41u
#define AIRY_IPC_PT_MAGIC1 0x50u
#define AIRY_IPC_PT_VERSION 1u
#define AIRY_IPC_PT_HEADER_SIZE 9u

/**
 * @brief 编码类型化 payload。
 *
 * JSON-RPC 类型按线上兼容约定直接复制正文（不加帧头）；TEXT/BINARY/
 * CONTROL/STATUS 输出自描述帧。UNKNOWN 及未知类型返回 -1。
 *
 * @param type    payload 类型
 * @param payload 负载起始地址（len>0 时不得为 NULL）
 * @param len     负载长度
 * @param out     输出缓冲区（AIRY_MALLOC 分配，调用方 AIRY_FREE）
 * @param out_len 输出长度
 * @return 0 成功；-1 参数非法或内存不足
 */
int airy_ipc_pt_encode(airy_ipc_payload_type_t type, const void *payload,
                       size_t len, void **out, size_t *out_len);

/**
 * @brief 解码类型化 payload（零拷贝）。
 *
 * 命中帧头时按帧解析；否则按内容归类：首个非空白字符为 '{'/'[' 视为
 * JSON-RPC，其余视为 TEXT。@p out_payload 指向 @p buf 内部，不单独释放。
 *
 * @param buf        输入缓冲区
 * @param len        输入长度
 * @param out_type   输出类型
 * @param out_payload 输出负载切片（指向 buf 内部）
 * @param out_len    输出负载长度
 * @return 0 成功；-1 参数非法/帧损坏
 */
int airy_ipc_pt_decode(const void *buf, size_t len,
                       airy_ipc_payload_type_t *out_type,
                       const void **out_payload, size_t *out_len);

/** @brief 判断缓冲区是否以 A-IPC 自描述帧开头。 */
int airy_ipc_pt_is_framed(const void *buf, size_t len);

/** @brief 类型名称（日志用，未知类型返回 "unknown"）。 */
const char *airy_ipc_pt_name(airy_ipc_payload_type_t type);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_IPC_PAYLOAD_H */
