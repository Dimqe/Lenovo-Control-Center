#include "lcc/ipc/PipeDacl.hpp"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace lcc::ipc {

namespace {

struct LocalFreeDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr != nullptr) {
            LocalFree(ptr);
        }
    }
};

using LocalUniquePtr = std::unique_ptr<void, LocalFreeDeleter>;

struct UniqueHandle {
    HANDLE handle{nullptr};

    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) noexcept : handle(h) {}
    ~UniqueHandle() {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
};

Error makeWin32Error(ErrorCode code, std::string message, DWORD win32Err, std::string context) {
    return Error{code, std::move(message), static_cast<uint32_t>(win32Err), std::move(context)};
}

Result<std::wstring> utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return Result<std::wstring>::ok(std::wstring{});
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        nullptr, 0);
    if (needed <= 0) {
        return Result<std::wstring>::err(makeWin32Error(
            ErrorCode::InvalidArgument,
            "Invalid UTF-8 string",
            GetLastError(),
            "ipc.dacl.utf8_to_wide"));
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        utf8.data(), static_cast<int>(utf8.size()),
        out.data(), needed);
    if (written != needed) {
        return Result<std::wstring>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "Failed to convert UTF-8 string to UTF-16",
            GetLastError(),
            "ipc.dacl.utf8_to_wide_write"));
    }
    return Result<std::wstring>::ok(std::move(out));
}

Result<std::string> wideToUtf8(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') {
        return Result<std::string>::ok(std::string{});
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "Failed to convert UTF-16 string to UTF-8",
            GetLastError(),
            "ipc.dacl.wide_to_utf8"));
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS,
        wide, -1, out.data(), needed, nullptr, nullptr);
    if (written <= 0) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "Failed to write UTF-8 conversion result",
            GetLastError(),
            "ipc.dacl.wide_to_utf8_write"));
    }
    return Result<std::string>::ok(std::move(out));
}

Result<std::string> sidToUtf8String(PSID sid) {
    if (sid == nullptr || !IsValidSid(sid)) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::InvalidArgument,
            "Invalid Win32 SID",
            ERROR_INVALID_SID,
            "ipc.dacl.sid_invalid"));
    }
    LPWSTR rawStr = nullptr;
    if (!ConvertSidToStringSidW(sid, &rawStr) || rawStr == nullptr) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "ConvertSidToStringSidW failed",
            GetLastError(),
            "ipc.dacl.convert_sid_to_string"));
    }
    LocalUniquePtr strGuard(rawStr);
    return wideToUtf8(rawStr);
}

bool isForbiddenBroadSid(PSID sid) noexcept {
    static constexpr WELL_KNOWN_SID_TYPE kForbidden[] = {
        WinWorldSid,              // S-1-1-0 (Everyone)
        WinBuiltinUsersSid,       // S-1-5-32-545 (Users)
        WinAuthenticatedUserSid,  // S-1-5-11 (Authenticated Users)
        WinAnonymousSid,          // S-1-5-7 (Anonymous)
        WinBuiltinGuestsSid,      // S-1-5-32-546 (Guests)
        WinInteractiveSid,        // S-1-5-4 (Interactive)
        WinNetworkSid,            // S-1-5-2 (Network)
    };
    for (WELL_KNOWN_SID_TYPE forbiddenType : kForbidden) {
        if (IsWellKnownSid(sid, forbiddenType)) {
            return true;
        }
    }
    return false;
}

Result<std::vector<uint8_t>> createWellKnownSidBytes(WELL_KNOWN_SID_TYPE sidType) {
    DWORD size = SECURITY_MAX_SID_SIZE;
    std::vector<uint8_t> buf(size);
    if (!CreateWellKnownSid(sidType, nullptr, buf.data(), &size)) {
        return Result<std::vector<uint8_t>>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "CreateWellKnownSid failed",
            GetLastError(),
            "ipc.dacl.well_known_sid"));
    }
    buf.resize(size);
    return Result<std::vector<uint8_t>>::ok(std::move(buf));
}

} // namespace

struct PipeDacl::Impl {
    SECURITY_ATTRIBUTES securityAttributes{};
    SECURITY_DESCRIPTOR securityDescriptor{};
    LocalUniquePtr dacl;

    Impl() {
        securityAttributes.nLength = sizeof(SECURITY_ATTRIBUTES);
        securityAttributes.lpSecurityDescriptor = &securityDescriptor;
        securityAttributes.bInheritHandle = FALSE;
    }
};

PipeDacl::PipeDacl(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

PipeDacl::PipeDacl(PipeDacl&& other) noexcept = default;
PipeDacl& PipeDacl::operator=(PipeDacl&& other) noexcept = default;
PipeDacl::~PipeDacl() = default;

Result<std::string> PipeDacl::currentProcessUserSid() {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "OpenProcessToken failed for current process",
            GetLastError(),
            "ipc.dacl.open_process_token"));
    }
    UniqueHandle token(rawToken);

    DWORD requiredBytes = 0;
    (void)GetTokenInformation(token.handle, TokenUser, nullptr, 0, &requiredBytes);
    if (requiredBytes == 0) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "GetTokenInformation(TokenUser) size query failed",
            GetLastError(),
            "ipc.dacl.token_user_size"));
    }

    std::vector<uint8_t> buffer(requiredBytes);
    if (!GetTokenInformation(token.handle, TokenUser, buffer.data(), requiredBytes, &requiredBytes)) {
        return Result<std::string>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "GetTokenInformation(TokenUser) failed",
            GetLastError(),
            "ipc.dacl.token_user"));
    }

    const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    return sidToUtf8String(tokenUser->User.Sid);
}

Result<PipeDacl> PipeDacl::createForUserSid(std::string_view userSidString) {
    if (userSidString.empty()) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::InvalidArgument,
            "User SID string must not be empty",
            ERROR_INVALID_SID,
            "ipc.dacl.empty_sid"));
    }

    auto wideSidRes = utf8ToWide(userSidString);
    if (!wideSidRes.hasValue()) {
        return Result<PipeDacl>::err(wideSidRes.error());
    }

    PSID rawUserSid = nullptr;
    if (!ConvertStringSidToSidW(wideSidRes.value().c_str(), &rawUserSid) || rawUserSid == nullptr) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::InvalidArgument,
            "Malformed User SID string",
            GetLastError(),
            "ipc.dacl.parse_user_sid"));
    }
    LocalUniquePtr userSidGuard(rawUserSid);

    if (!IsValidSid(rawUserSid) || isForbiddenBroadSid(rawUserSid)) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::IpcSecurityViolation,
            "Refusing to grant Named Pipe DACL access to overly broad or invalid SID",
            ERROR_INVALID_SID,
            "ipc.dacl.forbidden_sid"));
    }

    auto adminSidRes = createWellKnownSidBytes(WinBuiltinAdministratorsSid);
    if (!adminSidRes.hasValue()) {
        return Result<PipeDacl>::err(adminSidRes.error());
    }
    auto systemSidRes = createWellKnownSidBytes(WinLocalSystemSid);
    if (!systemSidRes.hasValue()) {
        return Result<PipeDacl>::err(systemSidRes.error());
    }

    // Build explicit ACE list: User SID (if distinct from Admin/System) + Administrators + SYSTEM.
    std::vector<EXPLICIT_ACCESSW> entries;
    entries.reserve(3);

    const bool userIsAdmin = EqualSid(rawUserSid, adminSidRes.value().data()) != FALSE;
    const bool userIsSystem = EqualSid(rawUserSid, systemSidRes.value().data()) != FALSE;

    if (!userIsAdmin && !userIsSystem) {
        EXPLICIT_ACCESSW eaUser{};
        eaUser.grfAccessPermissions = kUserPipeAccessMask;
        eaUser.grfAccessMode = SET_ACCESS;
        eaUser.grfInheritance = NO_INHERITANCE;
        eaUser.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        eaUser.Trustee.TrusteeType = TRUSTEE_IS_USER;
        eaUser.Trustee.ptstrName = reinterpret_cast<LPWSTR>(rawUserSid);
        entries.push_back(eaUser);
    }

    EXPLICIT_ACCESSW eaAdmin{};
    eaAdmin.grfAccessPermissions = kAdminPipeAccessMask;
    eaAdmin.grfAccessMode = SET_ACCESS;
    eaAdmin.grfInheritance = NO_INHERITANCE;
    eaAdmin.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    eaAdmin.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    eaAdmin.Trustee.ptstrName = reinterpret_cast<LPWSTR>(adminSidRes.value().data());
    entries.push_back(eaAdmin);

    EXPLICIT_ACCESSW eaSystem{};
    eaSystem.grfAccessPermissions = kAdminPipeAccessMask;
    eaSystem.grfAccessMode = SET_ACCESS;
    eaSystem.grfInheritance = NO_INHERITANCE;
    eaSystem.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    eaSystem.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    eaSystem.Trustee.ptstrName = reinterpret_cast<LPWSTR>(systemSidRes.value().data());
    entries.push_back(eaSystem);

    PACL rawAcl = nullptr;
    const DWORD aclErr = SetEntriesInAclW(
        static_cast<ULONG>(entries.size()),
        entries.data(),
        nullptr,
        &rawAcl);
    if (aclErr != ERROR_SUCCESS || rawAcl == nullptr) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "SetEntriesInAclW failed while constructing Named Pipe DACL",
            aclErr,
            "ipc.dacl.set_entries"));
    }

    auto impl = std::make_unique<Impl>();
    impl->dacl.reset(rawAcl);

    if (!InitializeSecurityDescriptor(&impl->securityDescriptor, SECURITY_DESCRIPTOR_REVISION)) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "InitializeSecurityDescriptor failed",
            GetLastError(),
            "ipc.dacl.init_sd"));
    }

    if (!SetSecurityDescriptorDacl(
            &impl->securityDescriptor,
            TRUE,
            static_cast<PACL>(impl->dacl.get()),
            FALSE)) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "SetSecurityDescriptorDacl failed",
            GetLastError(),
            "ipc.dacl.set_sd_dacl"));
    }

    if (!SetSecurityDescriptorControl(
            &impl->securityDescriptor,
            SE_DACL_PROTECTED,
            SE_DACL_PROTECTED)) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "SetSecurityDescriptorControl(SE_DACL_PROTECTED) failed",
            GetLastError(),
            "ipc.dacl.protect_dacl"));
    }

    if (!IsValidSecurityDescriptor(&impl->securityDescriptor)) {
        return Result<PipeDacl>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "Constructed security descriptor failed validation",
            GetLastError(),
            "ipc.dacl.validate_sd"));
    }

    return Result<PipeDacl>::ok(PipeDacl(std::move(impl)));
}

Result<PipeDacl> PipeDacl::createForCurrentUser() {
    auto sidRes = currentProcessUserSid();
    if (!sidRes.hasValue()) {
        return Result<PipeDacl>::err(sidRes.error());
    }
    return createForUserSid(sidRes.value());
}

bool PipeDacl::isValid() const noexcept {
    return impl_ != nullptr
        && impl_->dacl != nullptr
        && IsValidSecurityDescriptor(&impl_->securityDescriptor) != FALSE;
}

void* PipeDacl::nativeSecurityAttributes() const noexcept {
    if (!isValid()) {
        return nullptr;
    }
    return &impl_->securityAttributes;
}

bool PipeDacl::isDaclProtected() const noexcept {
    if (!isValid()) {
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (!GetSecurityDescriptorControl(&impl_->securityDescriptor, &control, &revision)) {
        return false;
    }
    return (control & SE_DACL_PROTECTED) != 0;
}

Result<std::vector<DaclAceInfo>> PipeDacl::inspectAces() const {
    if (!isValid()) {
        return Result<std::vector<DaclAceInfo>>::err(makeWin32Error(
            ErrorCode::InvalidArgument,
            "PipeDacl is not initialized",
            ERROR_INVALID_PARAMETER,
            "ipc.dacl.inspect_invalid"));
    }

    auto* acl = static_cast<PACL>(impl_->dacl.get());
    ACL_SIZE_INFORMATION sizeInfo{};
    if (!GetAclInformation(acl, &sizeInfo, sizeof(sizeInfo), AclSizeInformation)) {
        return Result<std::vector<DaclAceInfo>>::err(makeWin32Error(
            ErrorCode::SystemApiFailed,
            "GetAclInformation failed",
            GetLastError(),
            "ipc.dacl.get_acl_info"));
    }

    std::vector<DaclAceInfo> result;
    result.reserve(sizeInfo.AceCount);

    for (DWORD i = 0; i < sizeInfo.AceCount; ++i) {
        LPVOID rawAce = nullptr;
        if (!GetAce(acl, i, &rawAce) || rawAce == nullptr) {
            return Result<std::vector<DaclAceInfo>>::err(makeWin32Error(
                ErrorCode::SystemApiFailed,
                "GetAce failed during DACL inspection",
                GetLastError(),
                "ipc.dacl.get_ace"));
        }

        const auto* header = static_cast<const ACE_HEADER*>(rawAce);
        if (header->AceType == ACCESS_ALLOWED_ACE_TYPE) {
            const auto* allowAce = static_cast<const ACCESS_ALLOWED_ACE*>(rawAce);
            PSID aceSid = reinterpret_cast<PSID>(const_cast<DWORD*>(&allowAce->SidStart));
            auto sidStrRes = sidToUtf8String(aceSid);
            if (!sidStrRes.hasValue()) {
                return Result<std::vector<DaclAceInfo>>::err(sidStrRes.error());
            }
            result.push_back(DaclAceInfo{
                std::move(sidStrRes.value()),
                static_cast<uint32_t>(allowAce->Mask),
                true,
            });
        } else {
            result.push_back(DaclAceInfo{{}, 0u, false});
        }
    }

    return Result<std::vector<DaclAceInfo>>::ok(std::move(result));
}

} // namespace lcc::ipc
