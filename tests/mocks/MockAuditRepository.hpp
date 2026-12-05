#pragma once

#include "lcc/contracts/IAuditRepository.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockAuditRepository : public IAuditRepository {
public:
    MOCK_METHOD(Result<int64_t>, append, (const AuditEntry& entry), (override));
    MOCK_METHOD(Result<void>, updateResult, (int64_t auditId, AuditResult status, std::string_view errorMessage), (override));
    MOCK_METHOD(Result<std::vector<AuditEntry>>, queryRecent, (size_t limit, std::optional<std::string_view> moduleFilter), (override));
    MOCK_METHOD(Result<std::optional<AuditEntry>>, findById, (int64_t auditId), (override));
    MOCK_METHOD(Result<void>, markRolledBack, (int64_t auditId), (override));
};

} // namespace lcc::mocks
