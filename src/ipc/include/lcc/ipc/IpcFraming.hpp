#pragma once

#include "lcc/contracts/Result.hpp"
#include "lcc/ipc/IpcProtocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lcc::ipc {

/// Transport-agnostic byte reader callback.
/// Must read up to `buffer.size()` bytes into `buffer` and return the byte count read.
/// Returning `0` indicates clean EOF / peer disconnect.
using IpcByteReader = std::function<Result<size_t>(std::span<uint8_t> buffer)>;

/// Transport-agnostic byte writer callback.
/// Must write up to `data.size()` bytes and return the byte count written.
/// Returning `0` indicates broken pipe / closed transport.
using IpcByteWriter = std::function<Result<size_t>(std::span<const uint8_t> data)>;

/// Encodes a 32-bit payload length in explicit little-endian wire byte order.
[[nodiscard]] std::array<uint8_t, kFrameHeaderBytes> encodeLengthPrefix(uint32_t length) noexcept;

/// Decodes a 4-byte explicit little-endian length prefix.
[[nodiscard]] uint32_t decodeLengthPrefix(std::span<const uint8_t, kFrameHeaderBytes> header) noexcept;

/// Validates that `length` is within [1, kMaxFrameBytes] (262,144 bytes).
/// MUST be called prior to allocating any payload buffer.
[[nodiscard]] Result<void> validateFrameLength(uint32_t length) noexcept;

/// Encodes a complete wire frame: [4-byte LE length][UTF-8 payload].
/// Rejects empty or > 256 KB payloads before allocation.
[[nodiscard]] Result<std::vector<uint8_t>> encodeFrame(std::string_view utf8Payload);

/// Decodes a single self-contained wire frame buffer.
[[nodiscard]] Result<std::string> decodeSingleFrame(std::span<const uint8_t> frameBytes);

/// Writes a length-prefixed frame via `writer`, handling partial writes cleanly.
[[nodiscard]] Result<void> writeFrame(const IpcByteWriter& writer, std::string_view utf8Payload);

/// Reads a length-prefixed frame via `reader`, handling partial reads cleanly.
/// Validates the 4-byte header against [1, kMaxFrameBytes] BEFORE allocating payload memory.
[[nodiscard]] Result<std::string> readFrame(const IpcByteReader& reader);

} // namespace lcc::ipc
