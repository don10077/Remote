// Experimental FINISH_UPDATE reply handling. No hardware operations in this header.
#pragma once
#include <cstdint>
#include "libconcord.h"
#include "protocol_z.h"

/**
 * Accept a complete FINISH_UPDATE reply already received, or finish the older
 * empty-ACK handshake. Never discard the complete reply to wait for a second one.
 * @param reply TCP header and command payload, as returned by TCP_Read.
 * @param length Command payload length (does not include the five header bytes).
 * @param read Read into reply/length; takes whether an empty ACK is allowed.
 * @param ack Send the intermediary ACK used by the delayed-response handshake.
 * @return Zero only for a matching successful response; a protocol/transport error otherwise.
 */
template<class Read, class Ack>
int cre4a_wait_finish_reply(std::uint8_t* reply, std::uint32_t& length, Read read, Ack ack) {
    const auto empty = [&] { return reply[0] == TYPE_TCP_ACK && length == 0; };
    if (empty()) {
        if (const int err = ack()) return err;
        if (const int err = read(true)) return err;
        if (empty()) {
            if (const int err = read(false)) return err;
        }
    }
    if (length < 1 || reply[0] != TYPE_TCP_ACK || reply[3] != TYPE_RESPONSE ||
        reply[4] != COMMAND_FINISH_UPDATE)
        return LC_ERROR_INVALID_DATA_FROM_REMOTE;
    return reply[5] == STATUS_OK ? 0 : LC_ERROR_WRITE;
}
