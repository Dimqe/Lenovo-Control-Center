#include "lcc/ipc/CommandAllowlistValidator.hpp"
#include "lcc/ipc/IpcFraming.hpp"
#include "lcc/ipc/IpcProtocol.hpp"
#include "lcc/ipc/IpcSessionState.hpp"
#include "lcc/ipc/MutualSecurityVerifier.hpp"
#include "lcc/ipc/NamedPipeClient.hpp"
#include "lcc/ipc/NamedPipeServer.hpp"
#include "lcc/ipc/PipeDacl.hpp"

#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {

using namespace lcc;
using namespace lcc::ipc;

// ============================================================================
// Framing & Little-Endian Wire Encoding Tests
// ============================================================================

TEST(IpcFramingTest, ExplicitLittleEndianLengthPrefixEncodingAndDecoding) {
    const auto bytes = encodeLengthPrefix(0x01020304u);
    EXPECT_EQ(bytes[0], 0x04u);
    EXPECT_EQ(bytes[1], 0x03u);
    EXPECT_EQ(bytes[2], 0x02u);
    EXPECT_EQ(bytes[3], 0x01u);
    EXPECT_EQ(decodeLengthPrefix(bytes), 0x01020304u);
}

TEST(IpcFramingTest, EncodeDecodeBoundarySizesAndExact256KbCap) {
    EXPECT_EQ(kMaxFrameBytes, 262144u);
    EXPECT_EQ(kMaxFrameBytes, IIpcChannel::kMaxFrameBytes);

    // 1-byte minimum valid frame
    auto minEnc = encodeFrame("x");
    ASSERT_TRUE(minEnc.hasValue());
    EXPECT_EQ(minEnc.value().size(), 5u);
    auto minDec = decodeSingleFrame(minEnc.value());
    ASSERT_TRUE(minDec.hasValue());
    EXPECT_EQ(minDec.value(), "x");

    // Exact 256 KB maximum valid frame
    const std::string maxPayload(kMaxFrameBytes, 'A');
    auto maxEnc = encodeFrame(maxPayload);
    ASSERT_TRUE(maxEnc.hasValue());
    EXPECT_EQ(maxEnc.value().size(), kFrameHeaderBytes + kMaxFrameBytes);
    auto maxDec = decodeSingleFrame(maxEnc.value());
    ASSERT_TRUE(maxDec.hasValue());
    EXPECT_EQ(maxDec.value().size(), kMaxFrameBytes);
}

TEST(IpcFramingTest, RejectsZeroLengthAndOversizedFramesBeforeReadingPayload) {
    // Direct validation
    auto zeroRes = validateFrameLength(0u);
    ASSERT_FALSE(zeroRes.hasValue());
    EXPECT_EQ(zeroRes.error().code, ErrorCode::IpcSecurityViolation);

    auto overRes = validateFrameLength(static_cast<uint32_t>(kMaxFrameBytes + 1));
    ASSERT_FALSE(overRes.hasValue());
    EXPECT_EQ(overRes.error().code, ErrorCode::IpcSecurityViolation);

    auto hugeRes = validateFrameLength(0xFFFFFFFFu);
    ASSERT_FALSE(hugeRes.hasValue());
    EXPECT_EQ(hugeRes.error().code, ErrorCode::IpcSecurityViolation);

    // encodeFrame rejects empty and > 256 KB
    EXPECT_EQ(encodeFrame("").error().code, ErrorCode::IpcSecurityViolation);
    const std::string oversizedPayload(kMaxFrameBytes + 1, 'B');
    EXPECT_EQ(encodeFrame(oversizedPayload).error().code, ErrorCode::IpcSecurityViolation);

    // Streaming readFrame MUST reject oversized 0xFFFFFFFF header immediately after reading 4-byte header
    // WITHOUT attempting to allocate or read payload bytes.
    const auto hugeHeader = encodeLengthPrefix(0xFFFFFFFFu);
    size_t readCalls = 0;
    size_t offset = 0;
    auto reader = [&](std::span<uint8_t> dst) -> Result<size_t> {
        ++readCalls;
        if (offset >= hugeHeader.size()) {
            ADD_FAILURE() << "Reader must not be called for payload after oversized header rejection";
            return Result<size_t>::ok(0u);
        }
        const size_t n = std::min(dst.size(), hugeHeader.size() - offset);
        std::memcpy(dst.data(), hugeHeader.data() + offset, n);
        offset += n;
        return Result<size_t>::ok(n);
    };

    auto readRes = readFrame(reader);
    ASSERT_FALSE(readRes.hasValue());
    EXPECT_EQ(readRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(readCalls, 1u);
}

TEST(IpcFramingTest, HandlesPartialReadsAndPartialWritesCleanly) {
    const std::string payload = R"({"protocolVersion":1,"type":"handshake.hello","clientName":"legion-ui"})";

    // Partial writer: writes at most 3 bytes per call
    std::vector<uint8_t> wireBuffer;
    size_t writeCalls = 0;
    auto partialWriter = [&](std::span<const uint8_t> src) -> Result<size_t> {
        ++writeCalls;
        const size_t chunk = std::min<size_t>(src.size(), 3u);
        wireBuffer.insert(wireBuffer.end(), src.begin(), src.begin() + static_cast<std::ptrdiff_t>(chunk));
        return Result<size_t>::ok(chunk);
    };

    auto writeRes = writeFrame(partialWriter, payload);
    ASSERT_TRUE(writeRes.hasValue());
    EXPECT_GT(writeCalls, 5u);
    EXPECT_EQ(wireBuffer.size(), kFrameHeaderBytes + payload.size());

    // Partial reader: reads at most 2 bytes per call
    size_t readOffset = 0;
    size_t readCalls = 0;
    auto partialReader = [&](std::span<uint8_t> dst) -> Result<size_t> {
        ++readCalls;
        const size_t remaining = wireBuffer.size() - readOffset;
        const size_t chunk = std::min<size_t>({dst.size(), remaining, 2u});
        if (chunk > 0) {
            std::memcpy(dst.data(), wireBuffer.data() + readOffset, chunk);
            readOffset += chunk;
        }
        return Result<size_t>::ok(chunk);
    };

    auto readRes = readFrame(partialReader);
    ASSERT_TRUE(readRes.hasValue());
    EXPECT_GT(readCalls, 5u);
    EXPECT_EQ(readRes.value(), payload);
}

TEST(IpcFramingTest, HandlesTruncatedHeaderPrematureEofAndInterruptedWrite) {
    // Truncated 2-byte header -> EOF
    std::array<uint8_t, 2> shortHdr = {0x05u, 0x00u};
    size_t off1 = 0;
    auto shortReader = [&](std::span<uint8_t> dst) -> Result<size_t> {
        const size_t n = std::min(dst.size(), shortHdr.size() - off1);
        if (n > 0) {
            std::memcpy(dst.data(), shortHdr.data() + off1, n);
            off1 += n;
        }
        return Result<size_t>::ok(n);
    };
    auto r1 = readFrame(shortReader);
    ASSERT_FALSE(r1.hasValue());
    EXPECT_EQ(r1.error().code, ErrorCode::IpcConnectionFailed);

    // Header promises 10 bytes, stream only provides 4 bytes before EOF
    std::vector<uint8_t> truncatedFrame = {0x0Au, 0x00u, 0x00u, 0x00u, 'a', 'b', 'c', 'd'};
    size_t off2 = 0;
    auto eofReader = [&](std::span<uint8_t> dst) -> Result<size_t> {
        const size_t n = std::min(dst.size(), truncatedFrame.size() - off2);
        if (n > 0) {
            std::memcpy(dst.data(), truncatedFrame.data() + off2, n);
            off2 += n;
        }
        return Result<size_t>::ok(n);
    };
    auto r2 = readFrame(eofReader);
    ASSERT_FALSE(r2.hasValue());
    EXPECT_EQ(r2.error().code, ErrorCode::IpcConnectionFailed);

    // Interrupted write returns Timeout error cleanly
    auto failingWriter = [](std::span<const uint8_t>) -> Result<size_t> {
        return Result<size_t>::err(Error{ErrorCode::Timeout, "write timed out", 0, "test"});
    };
    auto wRes = writeFrame(failingWriter, "hello");
    ASSERT_FALSE(wRes.hasValue());
    EXPECT_EQ(wRes.error().code, ErrorCode::Timeout);
}

// ============================================================================
// Pipe Name & UUID Validation Tests
// ============================================================================

TEST(IpcProtocolTest, PipeIdAndPipeNameValidation) {
    const std::string validUuid = "550e8400-e29b-41d4-a716-446655440000";
    EXPECT_TRUE(isValidPipeId(validUuid));

    // Reject uppercase, traversal, wrong lengths, bad hyphen positions, non-hex
    EXPECT_FALSE(isValidPipeId(""));
    EXPECT_FALSE(isValidPipeId("550E8400-e29b-41d4-a716-446655440000"));
    EXPECT_FALSE(isValidPipeId("../550e8400-e29b-41d4-a716-446655440000"));
    EXPECT_FALSE(isValidPipeId("550e8400-e29b-41d4-a716-44665544000g"));
    EXPECT_FALSE(isValidPipeId("550e8400e29b41d4a716446655440000"));
    EXPECT_FALSE(isValidPipeId("550e8400-e29b-41d4-a716-44665544000\\"));

    auto built = buildPipeName(2u, validUuid);
    ASSERT_TRUE(built.hasValue());
    EXPECT_EQ(built.value(), R"(\\.\pipe\LegionControlCenter_v1_2_550e8400-e29b-41d4-a716-446655440000)");

    auto parsed = parsePipeName(built.value());
    ASSERT_TRUE(parsed.hasValue());
    EXPECT_EQ(parsed.value().sessionId, 2u);
    EXPECT_EQ(parsed.value().pipeId, validUuid);

    // Reject invalid pipe names
    EXPECT_FALSE(buildPipeName(1u, "not-a-uuid").hasValue());
    EXPECT_FALSE(parsePipeName(R"(\\.\pipe\WrongPrefix_1_550e8400-e29b-41d4-a716-446655440000)").hasValue());
    EXPECT_FALSE(parsePipeName(R"(\\.\pipe\LegionControlCenter_v1_01_550e8400-e29b-41d4-a716-446655440000)").hasValue());
    EXPECT_FALSE(parsePipeName(R"(\\.\pipe\LegionControlCenter_v1_abc_550e8400-e29b-41d4-a716-446655440000)").hasValue());
    EXPECT_FALSE(parsePipeName(R"(\\.\pipe\LegionControlCenter_v1_1_550e8400-e29b-41d4-a716-446655440000_extra)").hasValue());
}

// ============================================================================
// JSON-RPC Wire DTO Serialization & Validation Tests
// ============================================================================

TEST(IpcProtocolTest, HandshakeHelloAndAckRoundTrip) {
    HandshakeHello hello{kProtocolVersion, "legion-ui"};
    auto helloJson = serializeHandshakeHello(hello);
    ASSERT_TRUE(helloJson.hasValue());

    auto inspected = inspectMessageType(helloJson.value());
    ASSERT_TRUE(inspected.hasValue());
    EXPECT_EQ(inspected.value(), IpcMessageType::HandshakeHello);

    auto helloOut = deserializeHandshakeHello(helloJson.value());
    ASSERT_TRUE(helloOut.hasValue());
    EXPECT_EQ(helloOut.value().protocolVersion, kProtocolVersion);
    EXPECT_EQ(helloOut.value().clientName, "legion-ui");

    HandshakeAck ack{kProtocolVersion, "0123456789abcdef0123456789abcdef", 60u};
    auto ackJson = serializeHandshakeAck(ack);
    ASSERT_TRUE(ackJson.hasValue());

    auto ackOut = deserializeHandshakeAck(ackJson.value());
    ASSERT_TRUE(ackOut.hasValue());
    EXPECT_EQ(ackOut.value().sessionToken, ack.sessionToken);
    EXPECT_EQ(ackOut.value().idleTimeoutSeconds, 60u);
}

TEST(IpcProtocolTest, CommandRequestAndResponseRoundTrip) {
    CommandRequest req;
    req.sessionToken = "0123456789abcdef0123456789abcdef";
    req.requestId = 42u;
    req.nonce = "nonce-0001";
    req.command = "cleaner.purge_windows_temp";
    req.paramsJson = R"({"dryRun":false})";

    auto reqJson = serializeCommandRequest(req);
    ASSERT_TRUE(reqJson.hasValue());

    auto reqOut = deserializeCommandRequest(reqJson.value());
    ASSERT_TRUE(reqOut.hasValue());
    EXPECT_EQ(reqOut.value().requestId, 42u);
    EXPECT_EQ(reqOut.value().nonce, "nonce-0001");
    EXPECT_EQ(reqOut.value().command, "cleaner.purge_windows_temp");
    EXPECT_EQ(reqOut.value().paramsJson, R"({"dryRun":false})");

    CommandResponse resp;
    resp.requestId = 42u;
    resp.ok = true;
    resp.errorCode = ErrorCode::None;
    resp.resultJson = R"({"removedCount":12})";

    auto respJson = serializeCommandResponse(resp);
    ASSERT_TRUE(respJson.hasValue());

    auto respOut = deserializeCommandResponse(respJson.value());
    ASSERT_TRUE(respOut.hasValue());
    EXPECT_EQ(respOut.value().requestId, 42u);
    EXPECT_TRUE(respOut.value().ok);
    EXPECT_EQ(respOut.value().errorCode, ErrorCode::None);
    EXPECT_EQ(respOut.value().resultJson, R"({"removedCount":12})");
}

TEST(IpcProtocolTest, RejectsMalformedJsonWrongVersionAndInvalidFields) {
    // Malformed JSON
    auto badJson = deserializeHandshakeHello("{not-valid-json");
    ASSERT_FALSE(badJson.hasValue());
    EXPECT_EQ(badJson.error().code, ErrorCode::InvalidArgument);

    // Unsupported protocol version -> IpcSecurityViolation
    auto badVer = deserializeHandshakeHello(
        R"({"protocolVersion":99,"type":"handshake.hello","clientName":"legion-ui"})");
    ASSERT_FALSE(badVer.hasValue());
    EXPECT_EQ(badVer.error().code, ErrorCode::IpcSecurityViolation);

    // Wrong message type for target deserializer
    auto wrongType = deserializeCommandRequest(
        R"({"protocolVersion":1,"type":"handshake.hello","clientName":"legion-ui"})");
    ASSERT_FALSE(wrongType.hasValue());
    EXPECT_EQ(wrongType.error().code, ErrorCode::InvalidArgument);

    // Non-object params in CommandRequest
    auto badParams = deserializeCommandRequest(
        R"({"protocolVersion":1,"type":"command.request","sessionToken":"tok","requestId":1,"nonce":"n1","command":"cleaner.purge_windows_temp","params":["not-an-object"]})");
    ASSERT_FALSE(badParams.hasValue());
    EXPECT_EQ(badParams.error().code, ErrorCode::InvalidArgument);

    // Zero requestId rejected
    auto zeroReqId = deserializeCommandRequest(
        R"({"protocolVersion":1,"type":"command.request","sessionToken":"tok","requestId":0,"nonce":"n1","command":"cleaner.purge_windows_temp","params":{}})");
    ASSERT_FALSE(zeroReqId.hasValue());
    EXPECT_EQ(zeroReqId.error().code, ErrorCode::InvalidArgument);

    // Out-of-range ErrorCode in CommandResponse
    auto badErrCode = deserializeCommandResponse(
        R"({"protocolVersion":1,"type":"command.response","requestId":1,"ok":false,"errorCode":999,"errorMessage":"bad","win32Error":0,"result":{}})");
    ASSERT_FALSE(badErrCode.hasValue());
    EXPECT_EQ(badErrCode.error().code, ErrorCode::InvalidArgument);
}

// ============================================================================
// Milestone 2: CommandAllowlistValidator Tests
// ============================================================================

TEST(CommandAllowlistTest, AcceptsAllSevenFrozenCommandsWithValidSchemas) {
    // 1. startup.set_hklm_enabled
    {
        auto res = CommandAllowlistValidator::validate(
            "startup.set_hklm_enabled",
            R"({"entryName":"VendorTray","scope":"hklm_run","enabled":false})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::StartupSetHklmEnabled);
        const auto& p = std::get<StartupSetHklmEnabledParams>(res.value().params);
        EXPECT_EQ(p.entryName, "VendorTray");
        EXPECT_EQ(p.scope, StartupScope::HklmRun);
        EXPECT_FALSE(p.enabled);
    }

    // 2. cleaner.purge_windows_temp
    {
        auto res = CommandAllowlistValidator::validate(
            "cleaner.purge_windows_temp",
            R"({"minAgeHours":24,"dryRun":true})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::CleanerPurgeWindowsTemp);
        const auto& p = std::get<CleanerPurgeWindowsTempParams>(res.value().params);
        EXPECT_EQ(p.minAgeHours, 24u);
        EXPECT_TRUE(p.dryRun);
    }

    // 3. process.terminate_elevated
    {
        auto res = CommandAllowlistValidator::validate(
            "process.terminate_elevated",
            R"({"pid":4242,"creationTimeFileTime":133700000000000000,"gracefulFirst":true})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::ProcessTerminateElevated);
        const auto& p = std::get<ProcessTerminateElevatedParams>(res.value().params);
        EXPECT_EQ(p.pid, 4242u);
        EXPECT_EQ(p.creationTimeFileTime, 133700000000000000ULL);
        EXPECT_TRUE(p.gracefulFirst);
    }

    // 4. process.set_priority_elevated
    {
        auto res = CommandAllowlistValidator::validate(
            "process.set_priority_elevated",
            R"({"pid":4242,"creationTimeFileTime":133700000000000000,"priority":"above_normal"})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::ProcessSetPriorityElevated);
        const auto& p = std::get<ProcessSetPriorityElevatedParams>(res.value().params);
        EXPECT_EQ(p.priority, AllowedProcessPriority::AboveNormal);
    }

    // 5. settings.apply_machine_setting
    {
        auto res = CommandAllowlistValidator::validate(
            "settings.apply_machine_setting",
            R"({"settingId":"windows.game_mode","value":true})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::SettingsApplyMachineSetting);
        const auto& p = std::get<SettingsApplyMachineSettingParams>(res.value().params);
        EXPECT_EQ(p.settingId, "windows.game_mode");
        EXPECT_TRUE(std::get<bool>(p.value));
    }

    // 6. settings.rollback_machine_setting
    {
        auto res = CommandAllowlistValidator::validate(
            "settings.rollback_machine_setting",
            R"({"settingId":"windows.power.hibernate","expectedCurrentValue":0,"restoreValue":1,"overwriteConfirmed":false})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::SettingsRollbackMachineSetting);
        const auto& p = std::get<SettingsRollbackMachineSettingParams>(res.value().params);
        EXPECT_EQ(p.settingId, "windows.power.hibernate");
        EXPECT_EQ(std::get<int64_t>(p.expectedCurrentValue), 0);
        EXPECT_EQ(std::get<int64_t>(p.restoreValue), 1);
        EXPECT_FALSE(p.overwriteConfirmed);
    }

    // 7. sensor_bridge.manage_service
    {
        auto res = CommandAllowlistValidator::validate(
            "sensor_bridge.manage_service",
            R"({"operation":"query"})");
        ASSERT_TRUE(res.hasValue());
        EXPECT_EQ(res.value().command, PrivilegedCommand::SensorBridgeManageService);
        const auto& p = std::get<SensorBridgeManageServiceParams>(res.value().params);
        EXPECT_EQ(p.operation, SensorBridgeOperation::Query);
    }
}

TEST(CommandAllowlistTest, RejectsUnknownCommandsAndAdversarialParameters) {
    // Unknown / arbitrary commands -> IpcUnauthorizedCommand
    for (const char* badCmd : {"system.exec", "cmd.exe", "powershell.run", "", "STARTUP.SET_HKLM_ENABLED"}) {
        auto res = CommandAllowlistValidator::validate(badCmd, "{}");
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcUnauthorizedCommand);
    }

    // Non-object params -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate("sensor_bridge.manage_service", "[]").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate("sensor_bridge.manage_service", "\"query\"").error().code,
              ErrorCode::InvalidArgument);

    // Unexpected / injected path or shell fields -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "cleaner.purge_windows_temp",
                  R"({"minAgeHours":24,"dryRun":false,"path":"C:\\Windows\\System32"})").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "sensor_bridge.manage_service",
                  R"({"operation":"start","binaryPath":"C:\\evil.exe"})").error().code,
              ErrorCode::InvalidArgument);

    // Out-of-range age (< 24 hours) -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "cleaner.purge_windows_temp",
                  R"({"minAgeHours":12,"dryRun":true})").error().code,
              ErrorCode::InvalidArgument);

    // Forbidden Realtime priority -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "process.set_priority_elevated",
                  R"({"pid":100,"creationTimeFileTime":12345,"priority":"realtime"})").error().code,
              ErrorCode::InvalidArgument);

    // Zero PID or zero creationTimeFileTime -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "process.terminate_elevated",
                  R"({"pid":0,"creationTimeFileTime":12345,"gracefulFirst":true})").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "process.terminate_elevated",
                  R"({"pid":100,"creationTimeFileTime":0,"gracefulFirst":true})").error().code,
              ErrorCode::InvalidArgument);

    // Path traversal / registry injection in startup entryName & settingId -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "startup.set_hklm_enabled",
                  R"({"entryName":"..\\RunOnce\\Evil","scope":"hklm_run","enabled":false})").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "settings.apply_machine_setting",
                  R"({"settingId":"HKLM\\Software\\Evil","value":1})").error().code,
              ErrorCode::InvalidArgument);

    // Missing required fields & wrong JSON types -> InvalidArgument
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "startup.set_hklm_enabled",
                  R"({"entryName":"App","scope":"hklm_run"})").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "cleaner.purge_windows_temp",
                  R"({"minAgeHours":"24","dryRun":true})").error().code,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(CommandAllowlistValidator::validate(
                  "settings.apply_machine_setting",
                  R"({"settingId":"windows.game_mode","value":{"nested":true}})").error().code,
              ErrorCode::InvalidArgument);
}

// ============================================================================
// Milestone 2: IpcSessionState & Replay-Cache Security Tests
// ============================================================================

TEST(IpcSessionStateTest, GeneratesCryptographic128BitTokensAndComparesConstantTime) {
    IpcSessionState session1;
    auto tok1 = session1.beginHandshake();
    ASSERT_TRUE(tok1.hasValue());
    EXPECT_EQ(tok1.value().size(), IpcSessionState::kSessionTokenHexLength);
    for (char c : tok1.value()) {
        EXPECT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    IpcSessionState session2;
    auto tok2 = session2.beginHandshake();
    ASSERT_TRUE(tok2.hasValue());
    EXPECT_EQ(tok2.value().size(), IpcSessionState::kSessionTokenHexLength);
    EXPECT_NE(tok1.value(), tok2.value());

    EXPECT_TRUE(IpcSessionState::constantTimeEquals(tok1.value(), tok1.value()));
    EXPECT_FALSE(IpcSessionState::constantTimeEquals(tok1.value(), tok2.value()));
    EXPECT_FALSE(IpcSessionState::constantTimeEquals("abc", "abcd"));
}

TEST(IpcSessionStateTest, EnforcesHandshakeMonotonicRequestIdAndUniqueNonce) {
    IpcSessionState session;
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Unauthenticated);

    // Pre-handshake command MUST be rejected
    auto preRes = session.validateRequest("0123456789abcdef0123456789abcdef", 1u, "n1");
    ASSERT_FALSE(preRes.hasValue());
    EXPECT_EQ(preRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Invalidated);

    // Reset and establish handshake
    session.reset();
    auto tokRes = session.beginHandshake();
    ASSERT_TRUE(tokRes.hasValue());
    const std::string token = tokRes.value();
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Active);

    // Duplicate handshake on active session fails closed
    {
        IpcSessionState dupSession;
        ASSERT_TRUE(dupSession.beginHandshake().hasValue());
        auto dupRes = dupSession.beginHandshake();
        ASSERT_FALSE(dupRes.hasValue());
        EXPECT_EQ(dupRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(dupSession.lifecycle(), SessionLifecycle::Invalidated);
    }

    // Monotonically increasing requestId + unique nonces accepted
    ASSERT_TRUE(session.validateRequest(token, 1u, "nonce-1").hasValue());
    ASSERT_TRUE(session.validateRequest(token, 2u, "nonce-2").hasValue());
    ASSERT_TRUE(session.validateRequest(token, 10u, "nonce-3").hasValue());
    EXPECT_EQ(session.lastRequestId(), 10u);
    EXPECT_EQ(session.acceptedNonceCount(), 3u);

    // Duplicate requestId -> IpcSecurityViolation + invalidation
    auto dupIdRes = session.validateRequest(token, 10u, "nonce-4");
    ASSERT_FALSE(dupIdRes.hasValue());
    EXPECT_EQ(dupIdRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Invalidated);

    // Backward requestId -> IpcSecurityViolation
    session.reset();
    const std::string token2 = session.beginHandshake().value();
    EXPECT_NE(token, token2);
    ASSERT_TRUE(session.validateRequest(token2, 5u, "n-a").hasValue());
    auto backRes = session.validateRequest(token2, 4u, "n-b");
    ASSERT_FALSE(backRes.hasValue());
    EXPECT_EQ(backRes.error().code, ErrorCode::IpcSecurityViolation);

    // Zero requestId -> IpcSecurityViolation
    session.reset();
    const std::string token3 = session.beginHandshake().value();
    auto zeroRes = session.validateRequest(token3, 0u, "n-z");
    ASSERT_FALSE(zeroRes.hasValue());
    EXPECT_EQ(zeroRes.error().code, ErrorCode::IpcSecurityViolation);

    // Wrong token -> IpcSecurityViolation
    session.reset();
    const std::string token4 = session.beginHandshake().value();
    std::string wrongToken = token4;
    wrongToken[0] = (wrongToken[0] == 'a') ? 'b' : 'a';
    auto badTokRes = session.validateRequest(wrongToken, 1u, "n-w");
    ASSERT_FALSE(badTokRes.hasValue());
    EXPECT_EQ(badTokRes.error().code, ErrorCode::IpcSecurityViolation);

    // Reused nonce -> IpcSecurityViolation
    session.reset();
    const std::string token5 = session.beginHandshake().value();
    ASSERT_TRUE(session.validateRequest(token5, 1u, "reused-nonce").hasValue());
    auto replayRes = session.validateRequest(token5, 2u, "reused-nonce");
    ASSERT_FALSE(replayRes.hasValue());
    EXPECT_EQ(replayRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Invalidated);
}

TEST(IpcSessionStateTest, EnforcesReplayCacheCapFailClosedAndClearsOnInvalidate) {
    IpcSessionState session(4u);
    EXPECT_EQ(session.maxNoncesPerSession(), 4u);

    const std::string token = session.beginHandshake().value();
    ASSERT_TRUE(session.validateRequest(token, 1u, "n1").hasValue());
    ASSERT_TRUE(session.validateRequest(token, 2u, "n2").hasValue());
    ASSERT_TRUE(session.validateRequest(token, 3u, "n3").hasValue());
    ASSERT_TRUE(session.validateRequest(token, 4u, "n4").hasValue());
    EXPECT_EQ(session.acceptedNonceCount(), 4u);

    // 5th request hits strict replay-cache cap -> fail closed (no silent eviction!)
    auto capRes = session.validateRequest(token, 5u, "n5");
    ASSERT_FALSE(capRes.hasValue());
    EXPECT_EQ(capRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Invalidated);
    EXPECT_EQ(session.acceptedNonceCount(), 0u);
    EXPECT_EQ(session.lastRequestId(), 0u);
}

TEST(IpcSessionStateTest, RejectsConcurrentDuplicateNonceAndRequestId) {
    IpcSessionState session;
    const std::string token = session.beginHandshake().value();

    constexpr int kThreads = 8;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> accepted{0};
    std::atomic<int> rejected{0};

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
        workers.emplace_back([&]() {
            ready.fetch_add(1, std::memory_order_acq_rel);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            auto res = session.validateRequest(token, 1u, "same-concurrent-nonce");
            if (res.hasValue()) {
                accepted.fetch_add(1, std::memory_order_relaxed);
            } else {
                EXPECT_EQ(res.error().code, ErrorCode::IpcSecurityViolation);
                rejected.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    while (ready.load(std::memory_order_acquire) < kThreads) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);

    for (auto& t : workers) {
        t.join();
    }

    EXPECT_EQ(accepted.load(), 1);
    EXPECT_EQ(rejected.load(), kThreads - 1);
    EXPECT_EQ(session.lifecycle(), SessionLifecycle::Invalidated);
}

// ============================================================================
// Milestone 3: PipeDacl Tests
// ============================================================================

TEST(PipeDaclTest, CreatesProtectedDaclWithOnlyAllowedPrincipalsAndStrictMasks) {
    auto userSidRes = PipeDacl::currentProcessUserSid();
    ASSERT_TRUE(userSidRes.hasValue());
    const std::string& currentSid = userSidRes.value();
    ASSERT_FALSE(currentSid.empty());

    auto daclRes = PipeDacl::createForCurrentUser();
    ASSERT_TRUE(daclRes.hasValue()) << daclRes.error().message;
    const PipeDacl& dacl = daclRes.value();
    EXPECT_TRUE(dacl.isValid());
    EXPECT_TRUE(dacl.isDaclProtected());
    EXPECT_NE(dacl.nativeSecurityAttributes(), nullptr);

    auto acesRes = dacl.inspectAces();
    ASSERT_TRUE(acesRes.hasValue());
    const auto& aces = acesRes.value();

    // Must contain only current user (if distinct), Administrators (S-1-5-32-544), and SYSTEM (S-1-5-18).
    bool sawUser = false;
    bool sawAdmin = false;
    bool sawSystem = false;

    for (const auto& ace : aces) {
        EXPECT_TRUE(ace.isAllowAce);
        // Forbidden broad groups must NEVER appear
        EXPECT_NE(ace.sidString, "S-1-1-0");       // Everyone
        EXPECT_NE(ace.sidString, "S-1-5-32-545");  // BUILTIN\Users
        EXPECT_NE(ace.sidString, "S-1-5-11");      // Authenticated Users
        EXPECT_NE(ace.sidString, "S-1-5-7");       // Anonymous

        if (ace.sidString == currentSid) {
            sawUser = true;
            if (currentSid != "S-1-5-32-544" && currentSid != "S-1-5-18") {
                EXPECT_EQ(ace.accessMask, PipeDacl::kUserPipeAccessMask);
                // Non-admin user MUST NOT receive FILE_CREATE_PIPE_INSTANCE (0x00000004) or WRITE_DAC (0x00040000)
                EXPECT_EQ(ace.accessMask & 0x00000004u, 0u);
                EXPECT_EQ(ace.accessMask & 0x00040000u, 0u);
            }
        }
        if (ace.sidString == "S-1-5-32-544") {
            sawAdmin = true;
            EXPECT_EQ(ace.accessMask, PipeDacl::kAdminPipeAccessMask);
        }
        if (ace.sidString == "S-1-5-18") {
            sawSystem = true;
            EXPECT_EQ(ace.accessMask, PipeDacl::kAdminPipeAccessMask);
        }
    }

    EXPECT_TRUE(sawUser);
    EXPECT_TRUE(sawAdmin);
    EXPECT_TRUE(sawSystem);
    EXPECT_LE(aces.size(), 3u);
}

TEST(PipeDaclTest, RejectsMalformedAndForbiddenBroadSidsSafely) {
    EXPECT_EQ(PipeDacl::createForUserSid("").error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(PipeDacl::createForUserSid("not-a-valid-sid").error().code, ErrorCode::InvalidArgument);

    // Forbidden broad groups must be rejected with IpcSecurityViolation
    EXPECT_EQ(PipeDacl::createForUserSid("S-1-1-0").error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(PipeDacl::createForUserSid("S-1-5-32-545").error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(PipeDacl::createForUserSid("S-1-5-11").error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_EQ(PipeDacl::createForUserSid("S-1-5-7").error().code, ErrorCode::IpcSecurityViolation);
}

// ============================================================================
// Milestone 3: MutualSecurityVerifier Deterministic Unit Tests
// ============================================================================

class FakeProcessIdentityInspector final : public IProcessIdentityInspector {
public:
    Result<ProcessIdentitySnapshot> nextResult = Result<ProcessIdentitySnapshot>::err(
        Error{ErrorCode::IpcSecurityViolation, "not configured", 0, "fake"});

    Result<ProcessIdentitySnapshot> inspectProcess(uint32_t) const override {
        return nextResult;
    }
};

constexpr const char* kValidPinLower = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr const char* kValidPinUpper = "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
constexpr const char* kWrongPin = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

ProcessIdentitySnapshot makeValidSnapshot() {
    ProcessIdentitySnapshot snap;
    snap.pid = 4242u;
    snap.creationTimeFileTime = 133700000000000000ULL;
    snap.sessionId = 1u;
    snap.userSid = "S-1-5-21-100-200-300-1001";
    snap.isElevated = true;
    snap.canonicalExecutablePath = R"(\\?\C:\Program Files\LegionControlCenter\legion-helper.exe)";
    snap.authenticodeValid = true;
    snap.leafCertSha256 = kValidPinLower;
    return snap;
}

PeerVerificationPolicy makeValidHelperPolicy() {
    PeerVerificationPolicy policy;
    policy.expectedRole = PeerRole::ElevatedHelperServer;
    policy.expectedSessionId = 1u;
    policy.expectedUserSid = "S-1-5-21-100-200-300-1001";
    policy.expectedCanonicalPath = R"(c:/Program Files/LegionControlCenter/LEGION-HELPER.EXE)";
    policy.requireElevated = true;
    policy.pinnedCertSha256 = kValidPinUpper;
    policy.allowUnsignedDev = false;
    return policy;
}

TEST(MutualSecurityVerifierTest, AcceptsValidSignedPeerWithMatchingPinAndNormalizedPath) {
    auto inspector = std::make_shared<FakeProcessIdentityInspector>();
    inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(makeValidSnapshot());

    MutualSecurityVerifier verifier(inspector);
    auto res = verifier.verifyPeer(4242u, makeValidHelperPolicy());
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_EQ(res.value().pid, 4242u);
    EXPECT_EQ(res.value().canonicalExecutablePath, R"(C:\Program Files\LegionControlCenter\legion-helper.exe)");
}

TEST(MutualSecurityVerifierTest, RejectsForeignSidWrongSessionWrongPathAndNonElevatedServer) {
    auto inspector = std::make_shared<FakeProcessIdentityInspector>();
    MutualSecurityVerifier verifier(inspector);

    // Foreign SID
    {
        auto snap = makeValidSnapshot();
        snap.userSid = "S-1-5-21-999-999-999-1002";
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        auto res = verifier.verifyPeer(4242u, makeValidHelperPolicy());
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcSecurityViolation);
    }

    // Wrong Session ID
    {
        auto snap = makeValidSnapshot();
        snap.sessionId = 2u;
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        auto res = verifier.verifyPeer(4242u, makeValidHelperPolicy());
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcSecurityViolation);
    }

    // Wrong Canonical Path
    {
        auto snap = makeValidSnapshot();
        snap.canonicalExecutablePath = R"(C:\Temp\evil-helper.exe)";
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        auto res = verifier.verifyPeer(4242u, makeValidHelperPolicy());
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcSecurityViolation);
    }

    // Non-elevated helper server
    {
        auto snap = makeValidSnapshot();
        snap.isElevated = false;
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        auto res = verifier.verifyPeer(4242u, makeValidHelperPolicy());
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::IpcSecurityViolation);
    }
}

TEST(MutualSecurityVerifierTest, RejectsInspectionFailuresZeroPidAndZeroCreationTime) {
    auto inspector = std::make_shared<FakeProcessIdentityInspector>();
    MutualSecurityVerifier verifier(inspector);

    // Zero PID
    EXPECT_EQ(verifier.verifyPeer(0u, makeValidHelperPolicy()).error().code, ErrorCode::IpcSecurityViolation);

    // Inspector API error
    inspector->nextResult = Result<ProcessIdentitySnapshot>::err(
        Error{ErrorCode::SystemApiFailed, "OpenProcess failed", ERROR_ACCESS_DENIED, "test"});
    EXPECT_EQ(verifier.verifyPeer(4242u, makeValidHelperPolicy()).error().code, ErrorCode::IpcSecurityViolation);

    // Zero creation time (PID-reuse invariant violated)
    auto snap = makeValidSnapshot();
    snap.creationTimeFileTime = 0ULL;
    inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
    EXPECT_EQ(verifier.verifyPeer(4242u, makeValidHelperPolicy()).error().code, ErrorCode::IpcSecurityViolation);
}

TEST(MutualSecurityVerifierTest, EnforcesPinFormatThumbprintMatchAndUnsignedRejection) {
    auto inspector = std::make_shared<FakeProcessIdentityInspector>();
    inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(makeValidSnapshot());
    MutualSecurityVerifier verifier(inspector);

    // Missing pin -> fail closed
    {
        auto policy = makeValidHelperPolicy();
        policy.pinnedCertSha256.clear();
        EXPECT_EQ(verifier.verifyPeer(4242u, policy).error().code, ErrorCode::IpcSecurityViolation);
    }

    // Malformed pin (wrong length / non-hex) -> fail closed
    {
        auto policy = makeValidHelperPolicy();
        policy.pinnedCertSha256 = "0123456789abcdef";
        EXPECT_EQ(verifier.verifyPeer(4242u, policy).error().code, ErrorCode::IpcSecurityViolation);

        policy.pinnedCertSha256 = "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz";
        EXPECT_EQ(verifier.verifyPeer(4242u, policy).error().code, ErrorCode::IpcSecurityViolation);
    }

    // Mismatched thumbprint -> fail closed
    {
        auto policy = makeValidHelperPolicy();
        policy.pinnedCertSha256 = kWrongPin;
        EXPECT_EQ(verifier.verifyPeer(4242u, policy).error().code, ErrorCode::IpcSecurityViolation);
    }

    // Unsigned executable -> fail closed
    {
        auto snap = makeValidSnapshot();
        snap.authenticodeValid = false;
        snap.leafCertSha256.clear();
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        EXPECT_EQ(verifier.verifyPeer(4242u, makeValidHelperPolicy()).error().code, ErrorCode::IpcSecurityViolation);
    }

    // When build was NOT compiled with LCC_ALLOW_UNSIGNED_IPC_DEV=ON, setting policy.allowUnsignedDev=true
    // MUST still fail closed (zero runtime bypass).
    if (!MutualSecurityVerifier::isUnsignedDevAllowedInBuild()) {
        auto snap = makeValidSnapshot();
        snap.authenticodeValid = false;
        inspector->nextResult = Result<ProcessIdentitySnapshot>::ok(snap);
        auto policy = makeValidHelperPolicy();
        policy.pinnedCertSha256.clear();
        policy.allowUnsignedDev = true;
        EXPECT_EQ(verifier.verifyPeer(4242u, policy).error().code, ErrorCode::IpcSecurityViolation);
    }
}

TEST(MutualSecurityVerifierTest, PathNormalizationRejectsRelativeAndTraversalPaths) {
    auto ok = MutualSecurityVerifier::normalizeCanonicalPath(R"(\\?\c:/Program Files/LCC/legion-ui.exe)");
    ASSERT_TRUE(ok.hasValue());
    EXPECT_EQ(ok.value(), R"(C:\Program Files\LCC\legion-ui.exe)");

    EXPECT_FALSE(MutualSecurityVerifier::normalizeCanonicalPath("").hasValue());
    EXPECT_FALSE(MutualSecurityVerifier::normalizeCanonicalPath(R"(relative\legion-ui.exe)").hasValue());
    EXPECT_FALSE(MutualSecurityVerifier::normalizeCanonicalPath(R"(C:\Program Files\..\Windows\cmd.exe)").hasValue());
    EXPECT_FALSE(MutualSecurityVerifier::normalizeCanonicalPath(R"(C:\Program Files\LCC\)").hasValue());
}

// ============================================================================
// Milestone 3: Live Win32 Process Identity & Authenticode Integration Tests
// ============================================================================

TEST(Win32ProcessIdentityIntegrationTest, InspectsCurrentProcessAndRejectsUnsignedSelf) {
    auto inspector = MutualSecurityVerifier::createWin32Inspector();
    const uint32_t selfPid = static_cast<uint32_t>(GetCurrentProcessId());
    auto snapRes = inspector->inspectProcess(selfPid);
    ASSERT_TRUE(snapRes.hasValue()) << snapRes.error().message;

    const auto& snap = snapRes.value();
    EXPECT_EQ(snap.pid, selfPid);
    EXPECT_GT(snap.creationTimeFileTime, 0ULL);
    EXPECT_FALSE(snap.canonicalExecutablePath.empty());
    EXPECT_FALSE(snap.authenticodeValid); // Local dev test executable is unsigned

    auto currentSidRes = PipeDacl::currentProcessUserSid();
    ASSERT_TRUE(currentSidRes.hasValue());
    EXPECT_EQ(snap.userSid, currentSidRes.value());

    // Production verifier (without dev unsigned flag) MUST reject unsigned self executable
    MutualSecurityVerifier verifier(inspector);
    PeerVerificationPolicy policy;
    policy.expectedRole = PeerRole::UiClient;
    policy.expectedSessionId = snap.sessionId;
    policy.expectedUserSid = snap.userSid;
    policy.expectedCanonicalPath = snap.canonicalExecutablePath;
    policy.requireElevated = false;
    policy.pinnedCertSha256 = kValidPinLower;
    policy.allowUnsignedDev = false;

    auto verifyRes = verifier.verifyPeer(selfPid, policy);
    ASSERT_FALSE(verifyRes.hasValue());
    EXPECT_EQ(verifyRes.error().code, ErrorCode::IpcSecurityViolation);

    // Non-existent PID fails closed
    auto missingRes = inspector->inspectProcess(0xFFFFFFFEu);
    ASSERT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, ErrorCode::IpcSecurityViolation);
}

// ============================================================================
// Milestone 4 Gate: Live Non-Elevated Win32 DACL & CreateNamedPipeW Test
// ============================================================================

TEST(PipeDaclIntegrationTest, NonElevatedProcessCreatesFirstInstanceAndBlocksSecondInstanceAndPrivilegedRights) {
    // Verify current test process is running under a normal, non-elevated user token
    auto selfSnapRes = MutualSecurityVerifier::createWin32Inspector()->inspectProcess(
        static_cast<uint32_t>(GetCurrentProcessId()));
    ASSERT_TRUE(selfSnapRes.hasValue());
    const uint32_t sessionId = selfSnapRes.value().sessionId;
    const bool isElevated = selfSnapRes.value().isElevated;

    auto daclRes = PipeDacl::createForCurrentUser();
    ASSERT_TRUE(daclRes.hasValue()) << daclRes.error().message;
    auto* sa = static_cast<SECURITY_ATTRIBUTES*>(daclRes.value().nativeSecurityAttributes());
    ASSERT_NE(sa, nullptr);

    auto pipeNameRes = buildPipeName(sessionId, "11111111-2222-4333-8444-555555555555");
    ASSERT_TRUE(pipeNameRes.hasValue());
    const std::wstring pipeNameW(pipeNameRes.value().begin(), pipeNameRes.value().end());

    // 1. First instance with FILE_FLAG_FIRST_PIPE_INSTANCE + PIPE_REJECT_REMOTE_CLIENTS + maxInstances=1
    HANDLE hServer = CreateNamedPipeW(
        pipeNameW.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        65536,
        65536,
        0,
        sa);
    ASSERT_NE(hServer, INVALID_HANDLE_VALUE) << "CreateNamedPipeW failed with Win32 error: " << GetLastError();

    // 2. Second CreateNamedPipeW WITH FILE_FLAG_FIRST_PIPE_INSTANCE must fail with ERROR_ACCESS_DENIED
    HANDLE hDup1 = CreateNamedPipeW(
        pipeNameW.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        65536,
        65536,
        0,
        sa);
    EXPECT_EQ(hDup1, INVALID_HANDLE_VALUE);
    EXPECT_EQ(GetLastError(), static_cast<DWORD>(ERROR_ACCESS_DENIED));

    // 3. Second CreateNamedPipeW WITHOUT FILE_FLAG_FIRST_PIPE_INSTANCE must ALSO fail
    //    (blocked by maxInstances=1 AND absence of FILE_CREATE_PIPE_INSTANCE for non-admin user)
    HANDLE hDup2 = CreateNamedPipeW(
        pipeNameW.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        2,
        65536,
        65536,
        0,
        sa);
    EXPECT_EQ(hDup2, INVALID_HANDLE_VALUE);
    const DWORD dup2Err = GetLastError();
    EXPECT_TRUE(dup2Err == ERROR_ACCESS_DENIED || dup2Err == ERROR_PIPE_BUSY)
        << "Unexpected error creating second pipe instance: " << dup2Err;

    // 4. Non-elevated user MUST NOT be able to open with WRITE_OWNER or DELETE even as creator,
    //    and in production (where elevated helper is Owner = BUILTIN\Administrators), WRITE_DAC
    //    and FILE_CREATE_PIPE_INSTANCE are also denied by the DACL (verified via kernel AccessCheck below).
    if (!isElevated) {
        for (DWORD forbiddenMask : {static_cast<DWORD>(WRITE_OWNER), static_cast<DWORD>(DELETE)}) {
            HANDLE hForbidden = CreateFileW(
                pipeNameW.c_str(),
                forbiddenMask,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
            EXPECT_EQ(hForbidden, INVALID_HANDLE_VALUE);
            EXPECT_EQ(GetLastError(), static_cast<DWORD>(ERROR_ACCESS_DENIED));
            if (hForbidden != INVALID_HANDLE_VALUE) {
                CloseHandle(hForbidden);
                DisconnectNamedPipe(hServer);
            }
        }

        // Verify kernel AccessCheck against the production DACL with Owner = BUILTIN\Administrators
        // (matching elevated legion-helper.exe ownership): non-elevated user token MUST be denied
        // WRITE_DAC, WRITE_OWNER, DELETE, and FILE_CREATE_PIPE_INSTANCE (0x00000004).
        HANDLE hProcTok = nullptr;
        ASSERT_TRUE(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &hProcTok));
        HANDLE hImpTok = nullptr;
        ASSERT_TRUE(DuplicateToken(hProcTok, SecurityImpersonation, &hImpTok));
        CloseHandle(hProcTok);

        DWORD adminSidSize = SECURITY_MAX_SID_SIZE;
        std::vector<uint8_t> adminSid(adminSidSize);
        ASSERT_TRUE(CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, adminSid.data(), &adminSidSize));

        // Copy DACL onto a temporary SD whose Owner/Group = BUILTIN\Administrators
        SECURITY_DESCRIPTOR sdCopy{};
        ASSERT_TRUE(InitializeSecurityDescriptor(&sdCopy, SECURITY_DESCRIPTOR_REVISION));
        BOOL daclPresent = FALSE;
        PACL pDacl = nullptr;
        BOOL daclDefaulted = FALSE;
        ASSERT_TRUE(GetSecurityDescriptorDacl(sa->lpSecurityDescriptor, &daclPresent, &pDacl, &daclDefaulted));
        ASSERT_TRUE(daclPresent && pDacl != nullptr);
        ASSERT_TRUE(SetSecurityDescriptorOwner(&sdCopy, adminSid.data(), FALSE));
        ASSERT_TRUE(SetSecurityDescriptorGroup(&sdCopy, adminSid.data(), FALSE));
        ASSERT_TRUE(SetSecurityDescriptorDacl(&sdCopy, TRUE, pDacl, FALSE));

        GENERIC_MAPPING fileMapping{
            FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS
        };
        PRIVILEGE_SET privSet{};
        DWORD privSetLen = sizeof(privSet);
        DWORD granted = 0;
        BOOL accessStatus = FALSE;

        for (DWORD deniedMask : {
                 static_cast<DWORD>(WRITE_DAC),
                 static_cast<DWORD>(WRITE_OWNER),
                 static_cast<DWORD>(DELETE),
                 static_cast<DWORD>(FILE_CREATE_PIPE_INSTANCE)}) {
            privSetLen = sizeof(privSet);
            granted = 0;
            accessStatus = FALSE;
            ASSERT_TRUE(AccessCheck(
                &sdCopy, hImpTok, deniedMask, &fileMapping, &privSet, &privSetLen, &granted, &accessStatus));
            EXPECT_FALSE(accessStatus) << "AccessCheck unexpectedly allowed mask 0x" << std::hex << deniedMask;
        }

        // Allowed least-privilege client rights MUST pass AccessCheck
        const DWORD allowedClientMask =
            FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE;
        privSetLen = sizeof(privSet);
        granted = 0;
        accessStatus = FALSE;
        ASSERT_TRUE(AccessCheck(
            &sdCopy, hImpTok, allowedClientMask, &fileMapping, &privSet, &privSetLen, &granted, &accessStatus));
        EXPECT_TRUE(accessStatus);
        EXPECT_EQ(granted & allowedClientMask, allowedClientMask);

        CloseHandle(hImpTok);
    }

    // 5. Least-privilege client open (read/write data + attributes + synchronize, NO FILE_CREATE_PIPE_INSTANCE) succeeds
    HANDLE hClient = CreateFileW(
        pipeNameW.c_str(),
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
        nullptr);
    ASSERT_NE(hClient, INVALID_HANDLE_VALUE) << "Client CreateFileW failed with Win32 error: " << GetLastError();

    // Verify GetNamedPipeClientProcessId and GetNamedPipeServerProcessId succeed on the connected handles
    ULONG clientPid = 0;
    ULONG serverPid = 0;
    EXPECT_TRUE(GetNamedPipeClientProcessId(hServer, &clientPid));
    EXPECT_TRUE(GetNamedPipeServerProcessId(hClient, &serverPid));
    EXPECT_EQ(clientPid, GetCurrentProcessId());
    EXPECT_EQ(serverPid, GetCurrentProcessId());

    CloseHandle(hClient);
    DisconnectNamedPipe(hServer);
    CloseHandle(hServer);
}

// ============================================================================
// Milestone 4: NamedPipeServer & NamedPipeClient (IIpcChannel) Integration Tests
// ============================================================================

namespace {

/// Returns a deterministic FakeProcessIdentityInspector populated with the current PID,
/// real session ID / user SID, and synthetic Authenticode + pin for loopback transport tests
/// so that identical strict Release verification runs across Debug, Release, and CI (/WX).
struct LoopbackTestContext {
    uint32_t selfPid{0};
    uint32_t sessionId{0};
    std::string userSid;
    std::string uiPath{R"(C:\Program Files\LegionControlCenter\legion-ui.exe)"};
    std::string helperPath{R"(C:\Program Files\LegionControlCenter\legion-helper.exe)"};
    std::shared_ptr<FakeProcessIdentityInspector> uiInspector;
    std::shared_ptr<FakeProcessIdentityInspector> helperInspector;

    static LoopbackTestContext create() {
        LoopbackTestContext ctx;
        ctx.selfPid = static_cast<uint32_t>(GetCurrentProcessId());
        auto realSnap = MutualSecurityVerifier::createWin32Inspector()->inspectProcess(ctx.selfPid);
        EXPECT_TRUE(realSnap.hasValue());
        ctx.sessionId = realSnap.hasValue() ? realSnap.value().sessionId : 1u;
        ctx.userSid = realSnap.hasValue() ? realSnap.value().userSid : "S-1-5-21-1-2-3-1001";

        ProcessIdentitySnapshot uiSnap;
        uiSnap.pid = ctx.selfPid;
        uiSnap.creationTimeFileTime = realSnap.hasValue() ? realSnap.value().creationTimeFileTime : 123456ULL;
        uiSnap.sessionId = ctx.sessionId;
        uiSnap.userSid = ctx.userSid;
        uiSnap.isElevated = false;
        uiSnap.canonicalExecutablePath = ctx.uiPath;
        uiSnap.authenticodeValid = true;
        uiSnap.leafCertSha256 = kValidPinLower;

        ProcessIdentitySnapshot helperSnap = uiSnap;
        helperSnap.isElevated = true;
        helperSnap.canonicalExecutablePath = ctx.helperPath;

        ctx.uiInspector = std::make_shared<FakeProcessIdentityInspector>();
        ctx.uiInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(uiSnap);

        ctx.helperInspector = std::make_shared<FakeProcessIdentityInspector>();
        ctx.helperInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(helperSnap);
        return ctx;
    }

    NamedPipeServerConfig makeServerConfig(std::string pipeId) const {
        NamedPipeServerConfig cfg;
        cfg.sessionId = sessionId;
        cfg.pipeId = std::move(pipeId);
        cfg.allowedUserSid = userSid;
        cfg.clientPolicy.expectedRole = PeerRole::UiClient;
        cfg.clientPolicy.expectedSessionId = sessionId;
        cfg.clientPolicy.expectedUserSid = userSid;
        cfg.clientPolicy.expectedCanonicalPath = uiPath;
        cfg.clientPolicy.requireElevated = false;
        cfg.clientPolicy.pinnedCertSha256 = kValidPinLower;
        cfg.clientPolicy.allowUnsignedDev = false;
        cfg.identityInspector = uiInspector;
        return cfg;
    }

    NamedPipeClientConfig makeClientConfig(std::string pipeId) const {
        NamedPipeClientConfig cfg;
        cfg.sessionId = sessionId;
        cfg.pipeId = std::move(pipeId);
        cfg.serverPolicy.expectedRole = PeerRole::ElevatedHelperServer;
        cfg.serverPolicy.expectedSessionId = sessionId;
        cfg.serverPolicy.expectedUserSid = userSid;
        cfg.serverPolicy.expectedCanonicalPath = helperPath;
        cfg.serverPolicy.requireElevated = true;
        cfg.serverPolicy.pinnedCertSha256 = kValidPinLower;
        cfg.serverPolicy.allowUnsignedDev = false;
        cfg.identityInspector = helperInspector;
        return cfg;
    }
};

HANDLE openRawLoopbackClientPipe(const std::string& pipeName) {
    const std::wstring pipeNameW(pipeName.begin(), pipeName.end());
    return CreateFileW(
        pipeNameW.c_str(),
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
        0,
        nullptr,
        OPEN_EXISTING,
        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
        nullptr);
}

bool writeRawSync(HANDLE h, std::span<const uint8_t> data) {
    size_t off = 0;
    while (off < data.size()) {
        DWORD written = 0;
        if (!WriteFile(h, data.data() + off, static_cast<DWORD>(data.size() - off), &written, nullptr)
            || written == 0) {
            return false;
        }
        off += written;
    }
    return true;
}

Result<std::string> readRawFrameSync(HANDLE h) {
    return readFrame([h](std::span<uint8_t> dst) -> Result<size_t> {
        DWORD n = 0;
        if (!ReadFile(h, dst.data(), static_cast<DWORD>(dst.size()), &n, nullptr)) {
            const DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                return Result<size_t>::ok(0u);
            }
            return Result<size_t>::err(Error{ErrorCode::IpcConnectionFailed, "raw read failed", err, "test"});
        }
        return Result<size_t>::ok(static_cast<size_t>(n));
    });
}

} // namespace

TEST(NamedPipeTransportTest, EndToEndMutuallyAuthenticatedRoundTripAndAllowlistEnforcement) {
    const auto ctx = LoopbackTestContext::create();
    const std::string pipeId = "a1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5d";

    NamedPipeServer server(ctx.makeServerConfig(pipeId));
    ASSERT_TRUE(server.listen().hasValue());
    EXPECT_EQ(server.state(), ServerState::Listening);
    EXPECT_FALSE(server.isHandshakeAckSent());

    std::atomic<int> handlerCalls{0};
    auto handler = [&](const ValidatedCommand& cmd) -> Result<std::string> {
        handlerCalls.fetch_add(1, std::memory_order_relaxed);
        if (cmd.command == PrivilegedCommand::CleanerPurgeWindowsTemp) {
            return Result<std::string>::ok(R"({"purged":7})");
        }
        if (cmd.command == PrivilegedCommand::SensorBridgeManageService) {
            return Result<std::string>::ok(R"({"status":"stopped"})");
        }
        return Result<std::string>::err(Error{ErrorCode::InternalError, "unexpected", 0, "test"});
    };

    Result<ProcessIdentitySnapshot> acceptRes = Result<ProcessIdentitySnapshot>::err(
        Error{ErrorCode::InternalError, "not run", 0, "test"});
    std::thread serverThread([&]() {
        acceptRes = server.acceptAndAuthenticate(
            std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
        if (acceptRes.hasValue()) {
            (void)server.runSessionLoop(handler, std::chrono::milliseconds(3000));
        }
    });

    NamedPipeClient client(ctx.makeClientConfig(pipeId));
    IIpcChannel& channel = client;
    ASSERT_TRUE(channel.connect(std::chrono::milliseconds(3000)).hasValue());
    EXPECT_EQ(client.state(), ClientState::Authenticated);

    // 1. Valid allowlisted command via typed helper
    auto res1 = client.executeCommand(
        PrivilegedCommand::CleanerPurgeWindowsTemp,
        R"({"minAgeHours":24,"dryRun":true})",
        std::chrono::milliseconds(2000));
    ASSERT_TRUE(res1.hasValue()) << res1.error().message;
    EXPECT_EQ(res1.value(), R"({"purged":7})");

    // 2. Valid allowlisted command via frozen IIpcChannel::sendRequest
    auto res2 = channel.sendRequest(
        R"({"command":"sensor_bridge.manage_service","params":{"operation":"query"}})",
        std::chrono::milliseconds(2000));
    ASSERT_TRUE(res2.hasValue()) << res2.error().message;
    EXPECT_EQ(res2.value(), R"({"status":"stopped"})");

    // 3. Unknown command rejected with IpcUnauthorizedCommand without invoking handler
    auto res3 = channel.sendRequest(
        R"({"command":"system.exec","params":{"cmd":"whoami"}})",
        std::chrono::milliseconds(2000));
    ASSERT_FALSE(res3.hasValue());
    EXPECT_EQ(res3.error().code, ErrorCode::IpcUnauthorizedCommand);

    // 4. Invalid parameters on valid command rejected with InvalidArgument without invoking handler
    auto res4 = channel.sendRequest(
        R"({"command":"cleaner.purge_windows_temp","params":{"minAgeHours":1,"dryRun":false}})",
        std::chrono::milliseconds(2000));
    ASSERT_FALSE(res4.hasValue());
    EXPECT_EQ(res4.error().code, ErrorCode::InvalidArgument);

    EXPECT_EQ(handlerCalls.load(), 2);
    EXPECT_EQ(client.lastRequestId(), 4u);

    channel.close();
    server.stop();
    serverThread.join();

    ASSERT_TRUE(acceptRes.hasValue());
    EXPECT_TRUE(server.isHandshakeAckSent());
}

TEST(NamedPipeTransportTest, RejectsSecondServerInstanceOnSamePipeName) {
    const auto ctx = LoopbackTestContext::create();
    const std::string pipeId = "b1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5e";

    NamedPipeServer server1(ctx.makeServerConfig(pipeId));
    ASSERT_TRUE(server1.listen().hasValue());

    NamedPipeServer server2(ctx.makeServerConfig(pipeId));
    auto res2 = server2.listen();
    ASSERT_FALSE(res2.hasValue());
    EXPECT_EQ(res2.error().code, ErrorCode::AccessDenied);

    server1.stop();
}

TEST(NamedPipeTransportTest, RejectsUnverifiedClientAndNeverSendsHandshakeAck) {
    const auto ctx = LoopbackTestContext::create();
    const std::string pipeId = "c1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c5f";

    // Server expects a different canonical path -> client MUST fail verification
    auto srvCfg = ctx.makeServerConfig(pipeId);
    srvCfg.clientPolicy.expectedCanonicalPath = R"(C:\Program Files\LegionControlCenter\other-ui.exe)";

    NamedPipeServer server(std::move(srvCfg));
    ASSERT_TRUE(server.listen().hasValue());

    Result<ProcessIdentitySnapshot> acceptRes = Result<ProcessIdentitySnapshot>::err(
        Error{ErrorCode::InternalError, "not run", 0, "test"});
    std::thread serverThread([&]() {
        acceptRes = server.acceptAndAuthenticate(
            std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
    });

    NamedPipeClient client(ctx.makeClientConfig(pipeId));
    auto clientRes = client.connect(std::chrono::milliseconds(3000));
    serverThread.join();

    ASSERT_FALSE(acceptRes.hasValue());
    EXPECT_EQ(acceptRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_FALSE(server.isHandshakeAckSent());
    EXPECT_EQ(server.sessionLifecycle(), SessionLifecycle::Invalidated);
    EXPECT_FALSE(clientRes.hasValue());
}

TEST(NamedPipeTransportTest, RejectsUnverifiedServerBeforeSendingHandshakeHello) {
    const auto ctx = LoopbackTestContext::create();
    const std::string pipeId = "d1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c60";

    // Helper snapshot is NOT elevated -> client MUST reject server before sending handshake.hello
    auto helperSnap = ctx.helperInspector->nextResult.value();
    helperSnap.isElevated = false;
    ctx.helperInspector->nextResult = Result<ProcessIdentitySnapshot>::ok(helperSnap);

    NamedPipeServer server(ctx.makeServerConfig(pipeId));
    ASSERT_TRUE(server.listen().hasValue());

    Result<ProcessIdentitySnapshot> acceptRes = Result<ProcessIdentitySnapshot>::err(
        Error{ErrorCode::InternalError, "not run", 0, "test"});
    std::thread serverThread([&]() {
        acceptRes = server.acceptAndAuthenticate(
            std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
    });

    NamedPipeClient client(ctx.makeClientConfig(pipeId));
    auto clientRes = client.connect(std::chrono::milliseconds(3000));
    serverThread.join();

    ASSERT_FALSE(clientRes.hasValue());
    EXPECT_EQ(clientRes.error().code, ErrorCode::IpcSecurityViolation);
    EXPECT_FALSE(server.isHandshakeAckSent());
    EXPECT_FALSE(acceptRes.hasValue());
}

TEST(NamedPipeTransportTest, RejectsPreHandshakeOversizedAndReplayedFramesOverLivePipe) {
    const auto ctx = LoopbackTestContext::create();

    // Case A: Sending a CommandRequest BEFORE handshake.hello -> IpcSecurityViolation, no ACK sent
    {
        const std::string pipeId = "e1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c61";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        Result<ProcessIdentitySnapshot> acceptRes = Result<ProcessIdentitySnapshot>::err(
            Error{ErrorCode::InternalError, "not run", 0, "test"});
        std::thread t([&]() {
            acceptRes = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        CommandRequest fakeReq;
        fakeReq.sessionToken = "0123456789abcdef0123456789abcdef";
        fakeReq.requestId = 1u;
        fakeReq.nonce = "unauth-nonce";
        fakeReq.command = "sensor_bridge.manage_service";
        fakeReq.paramsJson = R"({"operation":"query"})";
        auto frame = encodeFrame(serializeCommandRequest(fakeReq).value()).value();
        EXPECT_TRUE(writeRawSync(hRaw, frame));
        // Keep client pipe handle open until server reads the adversarial frame and tears down the pipe.
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        ASSERT_FALSE(acceptRes.hasValue());
        EXPECT_EQ(acceptRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_FALSE(server.isHandshakeAckSent());
    }

    // Case B: Sending oversized > 256 KB header (0xFFFFFFFF) after handshake -> IpcSecurityViolation
    {
        const std::string pipeId = "e2b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c62";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        Result<void> serveRes = Result<void>::ok();
        std::thread t([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                serveRes = server.serveOneRequest(
                    [](const ValidatedCommand&) { return Result<std::string>::ok("{}"); },
                    std::chrono::milliseconds(3000));
            }
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        auto helloFrame = encodeFrame(serializeHandshakeHello(HandshakeHello{}).value()).value();
        ASSERT_TRUE(writeRawSync(hRaw, helloFrame));
        auto ackRaw = readRawFrameSync(hRaw);
        ASSERT_TRUE(ackRaw.hasValue());

        // Send only 4-byte 0xFFFFFFFF length prefix (no 4 GB payload!)
        const auto hugeHdr = encodeLengthPrefix(0xFFFFFFFFu);
        EXPECT_TRUE(writeRawSync(hRaw, hugeHdr));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        ASSERT_FALSE(serveRes.hasValue());
        EXPECT_EQ(serveRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(server.sessionLifecycle(), SessionLifecycle::Invalidated);
    }

    // Case C: Replaying the same nonce on a live authenticated pipe -> IpcSecurityViolation & session invalidated
    {
        const std::string pipeId = "e3b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c63";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        Result<void> secondServeRes = Result<void>::ok();
        std::thread t([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                auto first = server.serveOneRequest(
                    [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"ok":true})"); },
                    std::chrono::milliseconds(3000));
                if (first.hasValue()) {
                    secondServeRes = server.serveOneRequest(
                        [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"ok":true})"); },
                        std::chrono::milliseconds(3000));
                }
            }
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        ASSERT_TRUE(writeRawSync(hRaw, encodeFrame(serializeHandshakeHello(HandshakeHello{}).value()).value()));
        auto ackFrame = readRawFrameSync(hRaw);
        ASSERT_TRUE(ackFrame.hasValue());
        auto ack = deserializeHandshakeAck(ackFrame.value());
        ASSERT_TRUE(ack.hasValue());

        CommandRequest req1;
        req1.sessionToken = ack.value().sessionToken;
        req1.requestId = 1u;
        req1.nonce = "fixed-replay-nonce";
        req1.command = "sensor_bridge.manage_service";
        req1.paramsJson = R"({"operation":"query"})";
        ASSERT_TRUE(writeRawSync(hRaw, encodeFrame(serializeCommandRequest(req1).value()).value()));
        ASSERT_TRUE(readRawFrameSync(hRaw).hasValue());

        // Second request increments requestId to 2 but replays the exact same nonce
        CommandRequest req2 = req1;
        req2.requestId = 2u;
        EXPECT_TRUE(writeRawSync(hRaw, encodeFrame(serializeCommandRequest(req2).value()).value()));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        ASSERT_FALSE(secondServeRes.hasValue());
        EXPECT_EQ(secondServeRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(server.sessionLifecycle(), SessionLifecycle::Invalidated);
    }

    // Case D: Invalid sessionToken over a live authenticated pipe -> IpcSecurityViolation & invalidated
    {
        const std::string pipeId = "e4b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c64";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        Result<void> serveRes = Result<void>::ok();
        std::thread t([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                serveRes = server.serveOneRequest(
                    [](const ValidatedCommand&) { return Result<std::string>::ok("{}"); },
                    std::chrono::milliseconds(3000));
            }
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        ASSERT_TRUE(writeRawSync(hRaw, encodeFrame(serializeHandshakeHello(HandshakeHello{}).value()).value()));
        auto ackFrame = readRawFrameSync(hRaw);
        ASSERT_TRUE(ackFrame.hasValue());

        CommandRequest badTok;
        badTok.sessionToken = "00000000000000000000000000000000";
        badTok.requestId = 1u;
        badTok.nonce = "unique-nonce-bad-token";
        badTok.command = "sensor_bridge.manage_service";
        badTok.paramsJson = R"({"operation":"query"})";
        EXPECT_TRUE(writeRawSync(hRaw, encodeFrame(serializeCommandRequest(badTok).value()).value()));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        ASSERT_FALSE(serveRes.hasValue());
        EXPECT_EQ(serveRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(server.sessionLifecycle(), SessionLifecycle::Invalidated);
    }

    // Case E: Duplicate / backward requestId over a live authenticated pipe -> IpcSecurityViolation & invalidated
    {
        const std::string pipeId = "e5b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c65";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        Result<void> secondServeRes = Result<void>::ok();
        std::thread t([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                auto first = server.serveOneRequest(
                    [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"ok":true})"); },
                    std::chrono::milliseconds(3000));
                if (first.hasValue()) {
                    secondServeRes = server.serveOneRequest(
                        [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"ok":true})"); },
                        std::chrono::milliseconds(3000));
                }
            }
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        ASSERT_TRUE(writeRawSync(hRaw, encodeFrame(serializeHandshakeHello(HandshakeHello{}).value()).value()));
        auto ackFrame = readRawFrameSync(hRaw);
        ASSERT_TRUE(ackFrame.hasValue());
        auto ack = deserializeHandshakeAck(ackFrame.value());
        ASSERT_TRUE(ack.hasValue());

        CommandRequest req1;
        req1.sessionToken = ack.value().sessionToken;
        req1.requestId = 5u;
        req1.nonce = "nonce-req-5";
        req1.command = "sensor_bridge.manage_service";
        req1.paramsJson = R"({"operation":"query"})";
        ASSERT_TRUE(writeRawSync(hRaw, encodeFrame(serializeCommandRequest(req1).value()).value()));
        ASSERT_TRUE(readRawFrameSync(hRaw).hasValue());

        // Backward requestId (4 < 5) with fresh nonce -> must still fail closed
        CommandRequest req2 = req1;
        req2.requestId = 4u;
        req2.nonce = "nonce-req-4-fresh";
        EXPECT_TRUE(writeRawSync(hRaw, encodeFrame(serializeCommandRequest(req2).value()).value()));
        (void)FlushFileBuffers(hRaw);
        (void)readRawFrameSync(hRaw);
        CloseHandle(hRaw);
        t.join();

        ASSERT_FALSE(secondServeRes.hasValue());
        EXPECT_EQ(secondServeRes.error().code, ErrorCode::IpcSecurityViolation);
        EXPECT_EQ(server.sessionLifecycle(), SessionLifecycle::Invalidated);
    }

    // Case F: Client disconnects abruptly during handshake and server disconnects mid-request -> IpcConnectionFailed
    {
        const std::string pipeId1 = "e6b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c66";
        NamedPipeServer server1(ctx.makeServerConfig(pipeId1));
        ASSERT_TRUE(server1.listen().hasValue());

        Result<ProcessIdentitySnapshot> accRes = Result<ProcessIdentitySnapshot>::err(
            Error{ErrorCode::InternalError, "not run", 0, "test"});
        std::thread t1([&]() {
            accRes = server1.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
        });

        HANDLE hRaw = openRawLoopbackClientPipe(server1.pipeName());
        ASSERT_NE(hRaw, INVALID_HANDLE_VALUE);
        CloseHandle(hRaw);
        t1.join();
        ASSERT_FALSE(accRes.hasValue());
        EXPECT_EQ(accRes.error().code, ErrorCode::IpcConnectionFailed);
        EXPECT_FALSE(server1.isHandshakeAckSent());

        const std::string pipeId2 = "e7b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c67";
        NamedPipeServer server2(ctx.makeServerConfig(pipeId2));
        ASSERT_TRUE(server2.listen().hasValue());
        std::atomic<bool> clientHandshakeDone{false};
        std::thread t2([&]() {
            auto acc = server2.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                while (!clientHandshakeDone.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                // Drop pipe immediately after client finished handshake, before answering next request
                server2.stop();
            }
        });

        NamedPipeClient client(ctx.makeClientConfig(pipeId2));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());
        clientHandshakeDone.store(true, std::memory_order_release);
        t2.join();
        auto reqRes = client.executeCommand(
            PrivilegedCommand::SensorBridgeManageService,
            R"({"operation":"query"})",
            std::chrono::milliseconds(2000));
        ASSERT_FALSE(reqRes.hasValue());
        EXPECT_EQ(reqRes.error().code, ErrorCode::IpcConnectionFailed);
        client.close();
    }
}

TEST(NamedPipeTransportTest, TimeoutsServerStopWhileConnectingAndConcurrentRequests) {
    const auto ctx = LoopbackTestContext::create();

    // 1. Client connect timeout on non-existent pipe
    {
        NamedPipeClient client(ctx.makeClientConfig("f1b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c64"));
        auto res = client.connect(std::chrono::milliseconds(100));
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, ErrorCode::Timeout);
    }

    // 2. Server stop() wakes overlapped ConnectNamedPipe cleanly with ErrorCode::Cancelled
    {
        NamedPipeServer server(ctx.makeServerConfig("f2b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c65"));
        ASSERT_TRUE(server.listen().hasValue());

        Result<ProcessIdentitySnapshot> accRes = Result<ProcessIdentitySnapshot>::err(
            Error{ErrorCode::InternalError, "not run", 0, "test"});
        std::thread srvThread([&]() {
            accRes = server.acceptAndAuthenticate(
                std::chrono::milliseconds(5000), std::chrono::milliseconds(5000));
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        server.stop();
        srvThread.join();

        ASSERT_FALSE(accRes.hasValue());
        EXPECT_EQ(accRes.error().code, ErrorCode::Cancelled);
        EXPECT_EQ(server.state(), ServerState::Closed);
    }

    // 3. Concurrent sendRequest calls on one NamedPipeClient are serialized safely + concurrent close
    {
        const std::string pipeId = "f3b2c3d4-e5f6-4a7b-8c9d-0e1f2a3b4c66";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        std::atomic<int> served{0};
        std::thread srvThread([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                (void)server.runSessionLoop(
                    [&](const ValidatedCommand&) -> Result<std::string> {
                        const int n = served.fetch_add(1, std::memory_order_relaxed) + 1;
                        return Result<std::string>::ok(R"({"seq":)" + std::to_string(n) + "}");
                    },
                    std::chrono::milliseconds(3000));
            }
        });

        NamedPipeClient client(ctx.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        constexpr int kWorkers = 4;
        std::atomic<int> successes{0};
        std::vector<std::thread> workers;
        for (int i = 0; i < kWorkers; ++i) {
            workers.emplace_back([&]() {
                auto r = client.executeCommand(
                    PrivilegedCommand::SensorBridgeManageService,
                    R"({"operation":"query"})",
                    std::chrono::milliseconds(3000));
                if (r.hasValue()) {
                    successes.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        for (auto& w : workers) {
            w.join();
        }
        EXPECT_EQ(successes.load(), kWorkers);
        EXPECT_EQ(client.lastRequestId(), static_cast<uint64_t>(kWorkers));

        client.close();
        server.stop();
        srvThread.join();
    }
}

TEST(NamedPipeTransportTest, RepeatedConnectDisconnectCyclesAndConcurrentCloseDuringBlockedRequest) {
    const auto ctx = LoopbackTestContext::create();

    // Repeated clean connect/disconnect cycles
    const std::array<const char*, 3> pipeIds = {
        "a0000001-0000-4000-8000-000000000001",
        "a0000002-0000-4000-8000-000000000002",
        "a0000003-0000-4000-8000-000000000003",
    };

    for (const char* pid : pipeIds) {
        NamedPipeServer server(ctx.makeServerConfig(pid));
        ASSERT_TRUE(server.listen().hasValue());

        std::thread srvThread([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(2000), std::chrono::milliseconds(2000));
            if (acc.hasValue()) {
                (void)server.serveOneRequest(
                    [](const ValidatedCommand&) { return Result<std::string>::ok(R"({"cycle":true})"); },
                    std::chrono::milliseconds(2000));
            }
        });

        NamedPipeClient client(ctx.makeClientConfig(pid));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(2000)).hasValue());
        auto r = client.executeCommand(
            PrivilegedCommand::SensorBridgeManageService,
            R"({"operation":"query"})",
            std::chrono::milliseconds(2000));
        ASSERT_TRUE(r.hasValue());
        client.close();
        server.stop();
        srvThread.join();
    }

    // Concurrent client.close() while sendRequest is blocked waiting on a stalled server handler
    {
        const std::string pipeId = "a0000004-0000-4000-8000-000000000004";
        NamedPipeServer server(ctx.makeServerConfig(pipeId));
        ASSERT_TRUE(server.listen().hasValue());

        std::atomic<bool> inHandler{false};
        std::atomic<bool> releaseHandler{false};
        std::thread srvThread([&]() {
            auto acc = server.acceptAndAuthenticate(
                std::chrono::milliseconds(3000), std::chrono::milliseconds(3000));
            if (acc.hasValue()) {
                (void)server.serveOneRequest(
                    [&](const ValidatedCommand&) {
                        inHandler.store(true, std::memory_order_release);
                        while (!releaseHandler.load(std::memory_order_acquire)) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        }
                        return Result<std::string>::ok("{}");
                    },
                    std::chrono::milliseconds(5000));
            }
        });

        NamedPipeClient client(ctx.makeClientConfig(pipeId));
        ASSERT_TRUE(client.connect(std::chrono::milliseconds(3000)).hasValue());

        Result<std::string> sendRes = Result<std::string>::ok({});
        std::thread reqThread([&]() {
            sendRes = client.executeCommand(
                PrivilegedCommand::SensorBridgeManageService,
                R"({"operation":"query"})",
                std::chrono::milliseconds(5000));
        });

        while (!inHandler.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        // Calling close() while sendRequest is blocked MUST cancel overlapped ReadFile without deadlock
        client.close();
        reqThread.join();

        ASSERT_FALSE(sendRes.hasValue());
        EXPECT_TRUE(sendRes.error().code == ErrorCode::Cancelled
                    || sendRes.error().code == ErrorCode::IpcConnectionFailed);

        releaseHandler.store(true, std::memory_order_release);
        server.stop();
        srvThread.join();
    }
}

} // namespace

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
