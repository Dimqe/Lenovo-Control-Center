#pragma once

#include "lcc/contracts/IPrivilegedActionClient.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockPrivilegedActionClient : public IPrivilegedActionClient {
public:
    MOCK_METHOD(Result<std::string>, execute, (PrivilegedCommand command, std::string_view paramsJson), (override));
    MOCK_METHOD(bool, isHelperActive, (), (const, override));
    MOCK_METHOD(void, shutdown, (), (override));
};

} // namespace lcc::mocks
