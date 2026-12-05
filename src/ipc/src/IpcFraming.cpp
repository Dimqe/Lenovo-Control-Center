#include "lcc/ipc/IpcFraming.hpp"

#include <cstring>

namespace lcc::ipc {

namespace {

Result<void> readExact(const IpcByteReader& reader, std::span<uint8_t> destination) {
    size_t offset = 0;
    while (offset < destination.size()) {
        auto chunkRes = reader(destination.subspan(offset));
        if (!chunkRes.hasValue()) {
            return Result<void>::err(chunkRes.error());
        }
        const size_t n = chunkRes.value();
        if (n == 0) {
            return Result<void>::err(Error{
                ErrorCode::IpcConnectionFailed,
                "IPC stream closed unexpectedly before frame completed",
                0,
                "ipc.framing.eof",
            });
        }
        if (n > destination.size() - offset) {
            return Result<void>::err(Error{
                ErrorCode::InternalError,
                "IPC reader returned byte count exceeding buffer size",
                0,
                "ipc.framing.read_overflow",
            });
        }
        offset += n;
    }
    return Result<void>::ok();
}

Result<void> writeExact(const IpcByteWriter& writer, std::span<const uint8_t> source) {
    size_t offset = 0;
    while (offset < source.size()) {
        auto chunkRes = writer(source.subspan(offset));
        if (!chunkRes.hasValue()) {
            return Result<void>::err(chunkRes.error());
        }
        const size_t n = chunkRes.value();
        if (n == 0) {
            return Result<void>::err(Error{
                ErrorCode::IpcConnectionFailed,
                "IPC stream closed unexpectedly while writing frame",
                0,
                "ipc.framing.write_zero",
            });
        }
        if (n > source.size() - offset) {
            return Result<void>::err(Error{
                ErrorCode::InternalError,
                "IPC writer returned byte count exceeding buffer size",
                0,
                "ipc.framing.write_overflow",
            });
        }
        offset += n;
    }
    return Result<void>::ok();
}

} // namespace

std::array<uint8_t, kFrameHeaderBytes> encodeLengthPrefix(uint32_t length) noexcept {
    return {
        static_cast<uint8_t>(length & 0xFFu),
        static_cast<uint8_t>((length >> 8u) & 0xFFu),
        static_cast<uint8_t>((length >> 16u) & 0xFFu),
        static_cast<uint8_t>((length >> 24u) & 0xFFu),
    };
}

uint32_t decodeLengthPrefix(std::span<const uint8_t, kFrameHeaderBytes> header) noexcept {
    return static_cast<uint32_t>(header[0])
        | (static_cast<uint32_t>(header[1]) << 8u)
        | (static_cast<uint32_t>(header[2]) << 16u)
        | (static_cast<uint32_t>(header[3]) << 24u);
}

Result<void> validateFrameLength(uint32_t length) noexcept {
    if (length == 0) {
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC frame length must be greater than zero",
            0,
            "ipc.framing.zero_length",
        });
    }
    if (static_cast<size_t>(length) > kMaxFrameBytes) {
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC frame length exceeds maximum allowed 256 KB limit",
            0,
            "ipc.framing.oversized",
        });
    }
    return Result<void>::ok();
}

Result<std::vector<uint8_t>> encodeFrame(std::string_view utf8Payload) {
    if (utf8Payload.size() > kMaxFrameBytes) {
        return Result<std::vector<uint8_t>>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC payload exceeds maximum allowed 256 KB limit",
            0,
            "ipc.framing.encode_oversized",
        });
    }

    const uint32_t length = static_cast<uint32_t>(utf8Payload.size());
    if (auto validRes = validateFrameLength(length); !validRes.hasValue()) {
        return Result<std::vector<uint8_t>>::err(validRes.error());
    }

    std::vector<uint8_t> frame(kFrameHeaderBytes + utf8Payload.size());
    const auto header = encodeLengthPrefix(length);
    std::memcpy(frame.data(), header.data(), kFrameHeaderBytes);
    std::memcpy(frame.data() + kFrameHeaderBytes, utf8Payload.data(), utf8Payload.size());
    return Result<std::vector<uint8_t>>::ok(std::move(frame));
}

Result<std::string> decodeSingleFrame(std::span<const uint8_t> frameBytes) {
    if (frameBytes.size() < kFrameHeaderBytes) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "IPC frame is shorter than 4-byte length header",
            0,
            "ipc.framing.short_header",
        });
    }

    const uint32_t length = decodeLengthPrefix(frameBytes.first<kFrameHeaderBytes>());
    if (auto validRes = validateFrameLength(length); !validRes.hasValue()) {
        return Result<std::string>::err(validRes.error());
    }

    const size_t expectedTotal = kFrameHeaderBytes + static_cast<size_t>(length);
    if (frameBytes.size() != expectedTotal) {
        return Result<std::string>::err(Error{
            ErrorCode::IpcConnectionFailed,
            "IPC frame byte count does not match length prefix",
            0,
            "ipc.framing.length_mismatch",
        });
    }

    std::string payload(static_cast<size_t>(length), '\0');
    std::memcpy(payload.data(), frameBytes.data() + kFrameHeaderBytes, length);
    return Result<std::string>::ok(std::move(payload));
}

Result<void> writeFrame(const IpcByteWriter& writer, std::string_view utf8Payload) {
    if (!writer) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "IPC frame writer callback is null",
            0,
            "ipc.framing.null_writer",
        });
    }

    if (utf8Payload.size() > kMaxFrameBytes) {
        return Result<void>::err(Error{
            ErrorCode::IpcSecurityViolation,
            "IPC payload exceeds maximum allowed 256 KB limit",
            0,
            "ipc.framing.write_oversized",
        });
    }

    const uint32_t length = static_cast<uint32_t>(utf8Payload.size());
    if (auto validRes = validateFrameLength(length); !validRes.hasValue()) {
        return Result<void>::err(validRes.error());
    }

    const auto header = encodeLengthPrefix(length);
    if (auto hdrRes = writeExact(writer, header); !hdrRes.hasValue()) {
        return hdrRes;
    }

    const auto payloadBytes = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(utf8Payload.data()),
        utf8Payload.size());
    return writeExact(writer, payloadBytes);
}

Result<std::string> readFrame(const IpcByteReader& reader) {
    if (!reader) {
        return Result<std::string>::err(Error{
            ErrorCode::InvalidArgument,
            "IPC frame reader callback is null",
            0,
            "ipc.framing.null_reader",
        });
    }

    std::array<uint8_t, kFrameHeaderBytes> header{};
    if (auto hdrRes = readExact(reader, header); !hdrRes.hasValue()) {
        return Result<std::string>::err(hdrRes.error());
    }

    const uint32_t length = decodeLengthPrefix(header);
    // Security gate: reject zero-length and oversized (> 256 KB) frames BEFORE allocating payload memory.
    if (auto validRes = validateFrameLength(length); !validRes.hasValue()) {
        return Result<std::string>::err(validRes.error());
    }

    std::string payload(static_cast<size_t>(length), '\0');
    const auto payloadSpan = std::span<uint8_t>(
        reinterpret_cast<uint8_t*>(payload.data()),
        payload.size());
    if (auto bodyRes = readExact(reader, payloadSpan); !bodyRes.hasValue()) {
        return Result<std::string>::err(bodyRes.error());
    }

    return Result<std::string>::ok(std::move(payload));
}

} // namespace lcc::ipc
