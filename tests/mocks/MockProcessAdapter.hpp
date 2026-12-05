#pragma once

#include "lcc/contracts/IProcessAdapter.hpp"

#include <gmock/gmock.h>

namespace lcc::mocks {

class MockProcessAdapter : public IProcessAdapter {
public:
    MOCK_METHOD(Result<std::vector<ProcessInfo>>, enumerateProcesses, (), (override));
    MOCK_METHOD(Result<void>, terminateProcess, (uint32_t pid, uint64_t creationTimeFileTime, bool gracefulFirst), (override));
    MOCK_METHOD(Result<void>, setPriorityClass, (uint32_t pid, uint64_t creationTimeFileTime, ProcessPriority priority), (override));
};

} // namespace lcc::mocks
