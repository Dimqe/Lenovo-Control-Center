#pragma once

#include "lcc/contracts/IRollbackHandler.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockRollbackHandler : public IRollbackHandler {
public:
    MOCK_METHOD(std::string, supportedAction, (), (const, override));
    MOCK_METHOD(Result<void>, verifyCanRollback, (const AuditEntry& entry), (const, override));
    MOCK_METHOD(Result<void>, rollback, (const AuditEntry& entry, RollbackMode mode), (override));
};

} // namespace lcc::mocks
