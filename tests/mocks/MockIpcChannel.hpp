#pragma once

#include "lcc/contracts/IIpcChannel.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockIpcChannel : public IIpcChannel {
public:
    MOCK_METHOD(Result<void>, connect, (std::chrono::milliseconds timeout), (override));
    MOCK_METHOD(Result<std::string>, sendRequest, (std::string_view jsonPayload, std::chrono::milliseconds timeout), (override));
    MOCK_METHOD(void, close, (), (override));
};

} // namespace lcc::mocks
