#include "lcc/ipc/IpcProtocol.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <limits>

#if defined(NDEBUG) && defined(LCC_ALLOW_UNSIGNED_IPC_DEV) && (LCC_ALLOW_UNSIGNED_IPC_DEV != 0)
#error "LCC_ALLOW_UNSIGNED_IPC_DEV is strictly forbidden in Release (NDEBUG) builds."
#endif

namespace lcc::ipc {

namespace {

using json = nlohmann::json;

bool isLowerHex(char ch) noexcept {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
}

Error makeProtocolError(ErrorCode code, std::string message, std::string context) {
    return Error{code, std::move(message), 0, std::move(context)};
}

Result<json> parseEnvelopeObject(std::string_view jsonPayload, IpcMessageType expectedType) {
    if (jsonPayload.empty() || jsonPayload.size() > kMaxFrameBytes) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "IPC JSON payload size is out of allowed bounds",
            "ipc.protocol.size"));
    }

    const json parsed = json::parse(jsonPayload.begin(), jsonPayload.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Malformed IPC JSON envelope",
            "ipc.protocol.json_parse"));
    }

    if (!parsed.contains("protocolVersion") || !parsed["protocolVersion"].is_number_unsigned()) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid IPC protocolVersion",
            "ipc.protocol.version_missing"));
    }

    const uint64_t version = parsed["protocolVersion"].get<uint64_t>();
    if (version != kProtocolVersion) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "Unsupported IPC protocol version",
            "ipc.protocol.version_mismatch"));
    }

    if (!parsed.contains("type") || !parsed["type"].is_string()) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid IPC message type",
            "ipc.protocol.type_missing"));
    }

    const auto parsedType = parseMessageType(parsed["type"].get<std::string>());
    if (!parsedType.hasValue()) {
        return Result<json>::err(parsedType.error());
    }

    if (parsedType.value() != expectedType) {
        return Result<json>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Unexpected IPC message type",
            "ipc.protocol.type_mismatch"));
    }

    return Result<json>::ok(parsed);
}

Result<std::string> dumpWithinLimit(const json& obj, const char* context) {
    std::string encoded = obj.dump(-1, ' ', false, json::error_handler_t::replace);
    if (encoded.empty() || encoded.size() > kMaxFrameBytes) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "Serialized IPC message exceeds 256 KB frame limit",
            context));
    }
    return Result<std::string>::ok(std::move(encoded));
}

bool isValidErrorCodeValue(int32_t raw) noexcept {
    return raw >= static_cast<int32_t>(ErrorCode::None)
        && raw <= static_cast<int32_t>(ErrorCode::InternalError);
}

} // namespace

Result<IpcMessageType> parseMessageType(std::string_view wireName) {
    if (wireName == "handshake.hello") {
        return Result<IpcMessageType>::ok(IpcMessageType::HandshakeHello);
    }
    if (wireName == "handshake.ack") {
        return Result<IpcMessageType>::ok(IpcMessageType::HandshakeAck);
    }
    if (wireName == "command.request") {
        return Result<IpcMessageType>::ok(IpcMessageType::CommandRequest);
    }
    if (wireName == "command.response") {
        return Result<IpcMessageType>::ok(IpcMessageType::CommandResponse);
    }
    return Result<IpcMessageType>::err(makeProtocolError(
        ErrorCode::InvalidArgument,
        "Unknown IPC message type",
        "ipc.protocol.unknown_type"));
}

bool isValidPipeId(std::string_view pipeId) noexcept {
    // Canonical lowercase RFC 4122 UUID: xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx (36 chars)
    if (pipeId.size() != 36) {
        return false;
    }
    for (size_t i = 0; i < pipeId.size(); ++i) {
        const bool isHyphenPos = (i == 8 || i == 13 || i == 18 || i == 23);
        if (isHyphenPos) {
            if (pipeId[i] != '-') {
                return false;
            }
        } else if (!isLowerHex(pipeId[i])) {
            return false;
        }
    }
    return true;
}

Result<std::string> buildPipeName(uint32_t sessionId, std::string_view pipeId) {
    if (!isValidPipeId(pipeId)) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid IPC pipeId (expected lowercase canonical UUID)",
            "ipc.protocol.invalid_pipe_id"));
    }

    std::string fullName;
    fullName.reserve(kPipeNamePrefix.size() + 10 + 1 + pipeId.size());
    fullName.append(kPipeNamePrefix);
    fullName.append(std::to_string(sessionId));
    fullName.push_back('_');
    fullName.append(pipeId);
    return Result<std::string>::ok(std::move(fullName));
}

Result<ParsedPipeName> parsePipeName(std::string_view fullPipeName) {
    if (!fullPipeName.starts_with(kPipeNamePrefix)) {
        return Result<ParsedPipeName>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "IPC pipe name has invalid prefix",
            "ipc.protocol.pipe_prefix"));
    }

    const std::string_view rest = fullPipeName.substr(kPipeNamePrefix.size());
    const size_t sep = rest.find('_');
    if (sep == std::string_view::npos || sep == 0) {
        return Result<ParsedPipeName>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "IPC pipe name is missing session separator",
            "ipc.protocol.pipe_separator"));
    }

    const std::string_view sessionPart = rest.substr(0, sep);
    const std::string_view pipeIdPart = rest.substr(sep + 1);

    uint32_t sessionId = 0;
    const auto [ptr, ec] = std::from_chars(
        sessionPart.data(), sessionPart.data() + sessionPart.size(), sessionId, 10);
    if (ec != std::errc{} || ptr != sessionPart.data() + sessionPart.size()) {
        return Result<ParsedPipeName>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "IPC pipe name contains invalid session ID",
            "ipc.protocol.pipe_session_id"));
    }

    // Reject leading zeros on multi-digit session IDs (e.g. "01") for canonical form
    if (sessionPart.size() > 1 && sessionPart[0] == '0') {
        return Result<ParsedPipeName>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "IPC pipe name session ID must be canonical",
            "ipc.protocol.pipe_session_canonical"));
    }

    if (!isValidPipeId(pipeIdPart)) {
        return Result<ParsedPipeName>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "IPC pipe name contains invalid pipeId UUID",
            "ipc.protocol.pipe_uuid"));
    }

    return Result<ParsedPipeName>::ok(ParsedPipeName{sessionId, std::string(pipeIdPart)});
}

Result<IpcMessageType> inspectMessageType(std::string_view jsonPayload) {
    if (jsonPayload.empty() || jsonPayload.size() > kMaxFrameBytes) {
        return Result<IpcMessageType>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "IPC JSON payload size is out of allowed bounds",
            "ipc.protocol.inspect_size"));
    }

    const json parsed = json::parse(jsonPayload.begin(), jsonPayload.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<IpcMessageType>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Malformed IPC JSON envelope",
            "ipc.protocol.inspect_parse"));
    }

    if (!parsed.contains("protocolVersion") || !parsed["protocolVersion"].is_number_unsigned()
        || parsed["protocolVersion"].get<uint64_t>() != kProtocolVersion) {
        return Result<IpcMessageType>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "Unsupported or missing IPC protocolVersion",
            "ipc.protocol.inspect_version"));
    }

    if (!parsed.contains("type") || !parsed["type"].is_string()) {
        return Result<IpcMessageType>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid IPC message type",
            "ipc.protocol.inspect_type"));
    }

    return parseMessageType(parsed["type"].get<std::string>());
}

Result<std::string> serializeHandshakeHello(const HandshakeHello& msg) {
    if (msg.protocolVersion != kProtocolVersion || msg.clientName.empty() || msg.clientName.size() > 64) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid HandshakeHello fields",
            "ipc.protocol.hello_serialize"));
    }

    const json obj = {
        {"protocolVersion", msg.protocolVersion},
        {"type", std::string(messageTypeWireName(IpcMessageType::HandshakeHello))},
        {"clientName", msg.clientName},
    };
    return dumpWithinLimit(obj, "ipc.protocol.hello_dump");
}

Result<HandshakeHello> deserializeHandshakeHello(std::string_view jsonPayload) {
    auto env = parseEnvelopeObject(jsonPayload, IpcMessageType::HandshakeHello);
    if (!env.hasValue()) {
        return Result<HandshakeHello>::err(env.error());
    }

    const json& obj = env.value();
    if (!obj.contains("clientName") || !obj["clientName"].is_string()) {
        return Result<HandshakeHello>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid clientName in HandshakeHello",
            "ipc.protocol.hello_client"));
    }

    HandshakeHello msg;
    msg.protocolVersion = kProtocolVersion;
    msg.clientName = obj["clientName"].get<std::string>();
    if (msg.clientName.empty() || msg.clientName.size() > 64) {
        return Result<HandshakeHello>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid clientName length in HandshakeHello",
            "ipc.protocol.hello_client_len"));
    }
    return Result<HandshakeHello>::ok(std::move(msg));
}

Result<std::string> serializeHandshakeAck(const HandshakeAck& msg) {
    if (msg.protocolVersion != kProtocolVersion || msg.sessionToken.empty() || msg.idleTimeoutSeconds == 0) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid HandshakeAck fields",
            "ipc.protocol.ack_serialize"));
    }

    const json obj = {
        {"protocolVersion", msg.protocolVersion},
        {"type", std::string(messageTypeWireName(IpcMessageType::HandshakeAck))},
        {"sessionToken", msg.sessionToken},
        {"idleTimeoutSeconds", msg.idleTimeoutSeconds},
    };
    return dumpWithinLimit(obj, "ipc.protocol.ack_dump");
}

Result<HandshakeAck> deserializeHandshakeAck(std::string_view jsonPayload) {
    auto env = parseEnvelopeObject(jsonPayload, IpcMessageType::HandshakeAck);
    if (!env.hasValue()) {
        return Result<HandshakeAck>::err(env.error());
    }

    const json& obj = env.value();
    if (!obj.contains("sessionToken") || !obj["sessionToken"].is_string()
        || !obj.contains("idleTimeoutSeconds") || !obj["idleTimeoutSeconds"].is_number_unsigned()) {
        return Result<HandshakeAck>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid fields in HandshakeAck",
            "ipc.protocol.ack_fields"));
    }

    const uint64_t idleTimeout = obj["idleTimeoutSeconds"].get<uint64_t>();
    if (idleTimeout == 0 || idleTimeout > std::numeric_limits<uint32_t>::max()) {
        return Result<HandshakeAck>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Out-of-range idleTimeoutSeconds in HandshakeAck",
            "ipc.protocol.ack_timeout"));
    }

    HandshakeAck msg;
    msg.protocolVersion = kProtocolVersion;
    msg.sessionToken = obj["sessionToken"].get<std::string>();
    msg.idleTimeoutSeconds = static_cast<uint32_t>(idleTimeout);
    if (msg.sessionToken.empty()) {
        return Result<HandshakeAck>::err(makeProtocolError(
            ErrorCode::IpcSecurityViolation,
            "Empty sessionToken in HandshakeAck",
            "ipc.protocol.ack_token"));
    }
    return Result<HandshakeAck>::ok(std::move(msg));
}

Result<std::string> serializeCommandRequest(const CommandRequest& msg) {
    if (msg.protocolVersion != kProtocolVersion || msg.sessionToken.empty()
        || msg.requestId == 0 || msg.nonce.empty() || msg.command.empty()) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid CommandRequest fields",
            "ipc.protocol.req_serialize"));
    }

    const std::string_view paramsView = msg.paramsJson.empty() ? std::string_view("{}") : std::string_view(msg.paramsJson);
    const json paramsObj = json::parse(paramsView.begin(), paramsView.end(), nullptr, false);
    if (paramsObj.is_discarded() || !paramsObj.is_object()) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "CommandRequest paramsJson must be a valid JSON object",
            "ipc.protocol.req_params"));
    }

    const json obj = {
        {"protocolVersion", msg.protocolVersion},
        {"type", std::string(messageTypeWireName(IpcMessageType::CommandRequest))},
        {"sessionToken", msg.sessionToken},
        {"requestId", msg.requestId},
        {"nonce", msg.nonce},
        {"command", msg.command},
        {"params", paramsObj},
    };
    return dumpWithinLimit(obj, "ipc.protocol.req_dump");
}

Result<CommandRequest> deserializeCommandRequest(std::string_view jsonPayload) {
    auto env = parseEnvelopeObject(jsonPayload, IpcMessageType::CommandRequest);
    if (!env.hasValue()) {
        return Result<CommandRequest>::err(env.error());
    }

    const json& obj = env.value();
    if (!obj.contains("sessionToken") || !obj["sessionToken"].is_string()
        || !obj.contains("requestId") || !obj["requestId"].is_number_unsigned()
        || !obj.contains("nonce") || !obj["nonce"].is_string()
        || !obj.contains("command") || !obj["command"].is_string()
        || !obj.contains("params") || !obj["params"].is_object()) {
        return Result<CommandRequest>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid fields in CommandRequest",
            "ipc.protocol.req_fields"));
    }

    CommandRequest msg;
    msg.protocolVersion = kProtocolVersion;
    msg.sessionToken = obj["sessionToken"].get<std::string>();
    msg.requestId = obj["requestId"].get<uint64_t>();
    msg.nonce = obj["nonce"].get<std::string>();
    msg.command = obj["command"].get<std::string>();
    msg.paramsJson = obj["params"].dump(-1, ' ', false, json::error_handler_t::replace);

    if (msg.sessionToken.empty() || msg.requestId == 0 || msg.nonce.empty() || msg.command.empty()) {
        return Result<CommandRequest>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Empty required fields or zero requestId in CommandRequest",
            "ipc.protocol.req_empty"));
    }
    return Result<CommandRequest>::ok(std::move(msg));
}

Result<std::string> serializeCommandResponse(const CommandResponse& msg) {
    if (msg.protocolVersion != kProtocolVersion) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Invalid protocolVersion in CommandResponse",
            "ipc.protocol.resp_version"));
    }

    const std::string_view resultView = msg.resultJson.empty() ? std::string_view("{}") : std::string_view(msg.resultJson);
    const json resultObj = json::parse(resultView.begin(), resultView.end(), nullptr, false);
    if (resultObj.is_discarded() || !resultObj.is_object()) {
        return Result<std::string>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "CommandResponse resultJson must be a valid JSON object",
            "ipc.protocol.resp_result"));
    }

    const json obj = {
        {"protocolVersion", msg.protocolVersion},
        {"type", std::string(messageTypeWireName(IpcMessageType::CommandResponse))},
        {"requestId", msg.requestId},
        {"ok", msg.ok},
        {"errorCode", static_cast<int32_t>(msg.errorCode)},
        {"errorMessage", msg.errorMessage},
        {"win32Error", msg.win32Error},
        {"result", resultObj},
    };
    return dumpWithinLimit(obj, "ipc.protocol.resp_dump");
}

Result<CommandResponse> deserializeCommandResponse(std::string_view jsonPayload) {
    auto env = parseEnvelopeObject(jsonPayload, IpcMessageType::CommandResponse);
    if (!env.hasValue()) {
        return Result<CommandResponse>::err(env.error());
    }

    const json& obj = env.value();
    if (!obj.contains("requestId") || !obj["requestId"].is_number_unsigned()
        || !obj.contains("ok") || !obj["ok"].is_boolean()
        || !obj.contains("errorCode") || !obj["errorCode"].is_number_integer()
        || !obj.contains("errorMessage") || !obj["errorMessage"].is_string()
        || !obj.contains("win32Error") || !obj["win32Error"].is_number_unsigned()
        || !obj.contains("result") || !obj["result"].is_object()) {
        return Result<CommandResponse>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Missing or invalid fields in CommandResponse",
            "ipc.protocol.resp_fields"));
    }

    const int64_t rawCode = obj["errorCode"].get<int64_t>();
    if (rawCode < std::numeric_limits<int32_t>::min()
        || rawCode > std::numeric_limits<int32_t>::max()
        || !isValidErrorCodeValue(static_cast<int32_t>(rawCode))) {
        return Result<CommandResponse>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Out-of-range errorCode in CommandResponse",
            "ipc.protocol.resp_error_code"));
    }

    const uint64_t rawWin32 = obj["win32Error"].get<uint64_t>();
    if (rawWin32 > std::numeric_limits<uint32_t>::max()) {
        return Result<CommandResponse>::err(makeProtocolError(
            ErrorCode::InvalidArgument,
            "Out-of-range win32Error in CommandResponse",
            "ipc.protocol.resp_win32_error"));
    }

    CommandResponse msg;
    msg.protocolVersion = kProtocolVersion;
    msg.requestId = obj["requestId"].get<uint64_t>();
    msg.ok = obj["ok"].get<bool>();
    msg.errorCode = static_cast<ErrorCode>(static_cast<int32_t>(rawCode));
    msg.errorMessage = obj["errorMessage"].get<std::string>();
    msg.win32Error = static_cast<uint32_t>(rawWin32);
    msg.resultJson = obj["result"].dump(-1, ' ', false, json::error_handler_t::replace);
    return Result<CommandResponse>::ok(std::move(msg));
}

} // namespace lcc::ipc
