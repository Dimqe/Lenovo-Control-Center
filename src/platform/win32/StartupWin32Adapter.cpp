#include "StartupWin32Adapter.hpp"

#include <windows.h>
#include <comdef.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#include <taskschd.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <vector>

namespace lcc::platform::win32 {

namespace {

constexpr wchar_t kRunSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunOnceSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
constexpr wchar_t kApprovedRunSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr wchar_t kApprovedFolderSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder";

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    (void)WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

Error mapWin32Error(DWORD err, std::string msg, std::string ctx) {
    ErrorCode code = ErrorCode::SystemApiFailed;
    if (err == ERROR_ACCESS_DENIED) {
        code = ErrorCode::AccessDenied;
    } else if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        code = ErrorCode::NotFound;
    }
    return Error{code, std::move(msg), static_cast<uint32_t>(err), std::move(ctx)};
}

struct ScopedRegKey {
    HKEY key{nullptr};
    ~ScopedRegKey() {
        if (key != nullptr) {
            RegCloseKey(key);
        }
    }
};

struct ScopedComInit {
    bool initialized{false};
    ScopedComInit() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized = SUCCEEDED(hr);
    }
    ~ScopedComInit() {
        if (initialized) {
            CoUninitialize();
        }
    }
};

bool resolveRegistryApprovalTarget(
    optimizer::StartupLocation loc,
    HKEY& outRoot,
    const wchar_t*& outSubkey) noexcept {
    switch (loc) {
        case optimizer::StartupLocation::HkcuRun:
            outRoot = HKEY_CURRENT_USER;
            outSubkey = kApprovedRunSubkey;
            return true;
        case optimizer::StartupLocation::HklmRun:
            outRoot = HKEY_LOCAL_MACHINE;
            outSubkey = kApprovedRunSubkey;
            return true;
        case optimizer::StartupLocation::UserStartupFolder:
            outRoot = HKEY_CURRENT_USER;
            outSubkey = kApprovedFolderSubkey;
            return true;
        case optimizer::StartupLocation::CommonStartupFolder:
            outRoot = HKEY_LOCAL_MACHINE;
            outSubkey = kApprovedFolderSubkey;
            return true;
        default:
            return false;
    }
}

Result<StartupWin32Adapter::RawApprovalReadResult> readApprovalFromKey(
    HKEY root,
    std::wstring_view subkeyPath,
    std::string_view valueName) {
    StartupWin32Adapter::RawApprovalReadResult res;
    ScopedRegKey hKey;
    const std::wstring subkey(subkeyPath);
    const LONG openStatus = RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &hKey.key);
    if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) {
        res.format = optimizer::StartupApprovalFormat::Absent;
        res.enabled = true;
        return Result<StartupWin32Adapter::RawApprovalReadResult>::ok(res);
    }
    if (openStatus != ERROR_SUCCESS) {
        return Result<StartupWin32Adapter::RawApprovalReadResult>::err(
            mapWin32Error(static_cast<DWORD>(openStatus), "Failed to open StartupApproved key", "win32.startup.approved.open"));
    }

    const std::wstring wideName = utf8ToWide(valueName);
    DWORD type = 0;
    DWORD byteCount = 0;
    const LONG sizeStatus = RegQueryValueExW(
        hKey.key, wideName.c_str(), nullptr, &type, nullptr, &byteCount);
    if (sizeStatus == ERROR_FILE_NOT_FOUND) {
        res.format = optimizer::StartupApprovalFormat::Absent;
        res.enabled = true;
        return Result<StartupWin32Adapter::RawApprovalReadResult>::ok(res);
    }
    if (sizeStatus != ERROR_SUCCESS) {
        return Result<StartupWin32Adapter::RawApprovalReadResult>::err(
            mapWin32Error(static_cast<DWORD>(sizeStatus), "Failed to query StartupApproved value", "win32.startup.approved.query"));
    }
    if (type != REG_BINARY || byteCount != 12u) {
        res.format = optimizer::StartupApprovalFormat::Unsupported;
        res.enabled = true;
        return Result<StartupWin32Adapter::RawApprovalReadResult>::ok(res);
    }

    std::array<uint8_t, 12> buf{};
    DWORD readBytes = static_cast<DWORD>(buf.size());
    const LONG dataStatus = RegQueryValueExW(
        hKey.key, wideName.c_str(), nullptr, &type, buf.data(), &readBytes);
    if (dataStatus != ERROR_SUCCESS || type != REG_BINARY || readBytes != 12u) {
        res.format = optimizer::StartupApprovalFormat::Unsupported;
        res.enabled = true;
        return Result<StartupWin32Adapter::RawApprovalReadResult>::ok(res);
    }

    const auto parsed = optimizer::parseStartupApprovedBytes(buf);
    res.format = parsed.format;
    res.enabled = parsed.enabled;
    if (parsed.format == optimizer::StartupApprovalFormat::Valid) {
        res.rawBytes = buf;
    }
    return Result<StartupWin32Adapter::RawApprovalReadResult>::ok(res);
}

void applyApprovalToEntry(optimizer::StartupEntry& entry) {
    HKEY root = nullptr;
    const wchar_t* approvedSubkey = nullptr;
    if (!resolveRegistryApprovalTarget(entry.location, root, approvedSubkey)) {
        entry.approvalFormat = optimizer::StartupApprovalFormat::NotApplicable;
        return;
    }
    auto ap = readApprovalFromKey(root, approvedSubkey, entry.entryName);
    if (!ap.hasValue()) {
        entry.approvalFormat = optimizer::StartupApprovalFormat::Unsupported;
        entry.enabled = true;
        return;
    }
    entry.approvalFormat = ap.value().format;
    entry.enabled = ap.value().enabled;
    entry.rawApprovalBytes = ap.value().rawBytes;
}

void enumerateRegistryRunKey(
    HKEY root,
    const wchar_t* subkey,
    optimizer::StartupLocation location,
    std::vector<optimizer::StartupEntry>& out) {
    ScopedRegKey hKey;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &hKey.key) != ERROR_SUCCESS) {
        return;
    }

    DWORD valueCount = 0;
    DWORD maxNameChars = 0;
    DWORD maxDataBytes = 0;
    if (RegQueryInfoKeyW(
            hKey.key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
            &valueCount, &maxNameChars, &maxDataBytes, nullptr, nullptr) != ERROR_SUCCESS) {
        return;
    }

    std::vector<wchar_t> nameBuf(static_cast<size_t>(maxNameChars) + 2u, L'\0');
    std::vector<BYTE> dataBuf(static_cast<size_t>(maxDataBytes) + 4u, 0);

    for (DWORD i = 0; i < valueCount; ++i) {
        DWORD nameLen = static_cast<DWORD>(nameBuf.size());
        DWORD dataLen = static_cast<DWORD>(dataBuf.size());
        DWORD type = 0;
        const LONG status = RegEnumValueW(
            hKey.key, i, nameBuf.data(), &nameLen, nullptr, &type, dataBuf.data(), &dataLen);
        if (status != ERROR_SUCCESS) {
            continue;
        }
        if (type != REG_SZ && type != REG_EXPAND_SZ) {
            continue;
        }
        const std::wstring_view nameView(nameBuf.data(), nameLen);
        if (nameView.empty()) {
            continue;
        }

        const size_t wcharCount = dataLen / sizeof(wchar_t);
        std::wstring cmdW(reinterpret_cast<const wchar_t*>(dataBuf.data()), wcharCount);
        while (!cmdW.empty() && cmdW.back() == L'\0') {
            cmdW.pop_back();
        }

        optimizer::StartupEntry entry;
        entry.location = location;
        entry.entryName = wideToUtf8(nameView);
        entry.command = wideToUtf8(cmdW);
        applyApprovalToEntry(entry);
        out.push_back(std::move(entry));
    }
}

Result<optimizer::StartupEntry> readSingleRegistryRunEntry(
    HKEY root,
    const wchar_t* subkey,
    optimizer::StartupLocation location,
    std::string_view entryName) {
    ScopedRegKey hKey;
    const LONG openStatus = RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE, &hKey.key);
    if (openStatus != ERROR_SUCCESS) {
        return Result<optimizer::StartupEntry>::err(
            mapWin32Error(static_cast<DWORD>(openStatus), "Registry startup key unavailable", "win32.startup.reg.open"));
    }

    const std::wstring wideName = utf8ToWide(entryName);
    DWORD type = 0;
    DWORD dataLen = 0;
    const LONG qStatus = RegQueryValueExW(hKey.key, wideName.c_str(), nullptr, &type, nullptr, &dataLen);
    if (qStatus != ERROR_SUCCESS) {
        return Result<optimizer::StartupEntry>::err(
            mapWin32Error(static_cast<DWORD>(qStatus), "Startup registry entry not found", "win32.startup.reg.query"));
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::InvalidArgument,
            "Startup registry value is not a string command",
            0,
            "win32.startup.reg.type"});
    }

    std::vector<BYTE> dataBuf(static_cast<size_t>(dataLen) + 4u, 0);
    DWORD readLen = dataLen;
    if (RegQueryValueExW(hKey.key, wideName.c_str(), nullptr, &type, dataBuf.data(), &readLen) != ERROR_SUCCESS) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to read startup registry command",
            0,
            "win32.startup.reg.read"});
    }

    const size_t wcharCount = readLen / sizeof(wchar_t);
    std::wstring cmdW(reinterpret_cast<const wchar_t*>(dataBuf.data()), wcharCount);
    while (!cmdW.empty() && cmdW.back() == L'\0') {
        cmdW.pop_back();
    }

    optimizer::StartupEntry entry;
    entry.location = location;
    entry.entryName = std::string(entryName);
    entry.command = wideToUtf8(cmdW);
    applyApprovalToEntry(entry);
    return Result<optimizer::StartupEntry>::ok(std::move(entry));
}

std::wstring getKnownStartupFolderPath(REFKNOWNFOLDERID folderId) {
    PWSTR rawPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &rawPath)) || rawPath == nullptr) {
        return {};
    }
    std::wstring path(rawPath);
    CoTaskMemFree(rawPath);
    return path;
}

bool isDesktopIni(const wchar_t* fileName) {
    return _wcsicmp(fileName, L"desktop.ini") == 0;
}

void enumerateStartupFolder(
    REFKNOWNFOLDERID folderId,
    optimizer::StartupLocation location,
    std::vector<optimizer::StartupEntry>& out) {
    const std::wstring dir = getKnownStartupFolderPath(folderId);
    if (dir.empty()) {
        return;
    }

    const std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            continue;
        }
        if (isDesktopIni(fd.cFileName)) {
            continue;
        }

        optimizer::StartupEntry entry;
        entry.location = location;
        entry.entryName = wideToUtf8(fd.cFileName);
        entry.command = wideToUtf8(dir + L"\\" + fd.cFileName);
        applyApprovalToEntry(entry);
        out.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &fd) != 0);

    FindClose(hFind);
}

Result<optimizer::StartupEntry> readSingleStartupFolderEntry(
    REFKNOWNFOLDERID folderId,
    optimizer::StartupLocation location,
    std::string_view entryName) {
    if (!optimizer::isValidStartupEntryName(entryName)) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid startup folder filename",
            0,
            "win32.startup.folder.name"});
    }
    const std::wstring dir = getKnownStartupFolderPath(folderId);
    if (dir.empty()) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::NotFound,
            "Startup folder path unavailable",
            0,
            "win32.startup.folder.path"});
    }
    const std::wstring fullPath = dir + L"\\" + utf8ToWide(entryName);
    const DWORD attrs = GetFileAttributesW(fullPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return Result<optimizer::StartupEntry>::err(
            mapWin32Error(GetLastError(), "Startup folder item not found", "win32.startup.folder.attrs"));
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::ProtectedTarget,
            "Startup folder entry is a directory or reparse point",
            0,
            "win32.startup.folder.reparse"});
    }

    optimizer::StartupEntry entry;
    entry.location = location;
    entry.entryName = std::string(entryName);
    entry.command = wideToUtf8(fullPath);
    applyApprovalToEntry(entry);
    return Result<optimizer::StartupEntry>::ok(std::move(entry));
}

struct TaskMetadata {
    std::string name;
    std::string path;
    std::string folder;
    std::string author;
    std::string principalUserId;
    std::string command;
    bool enabled{false};
    bool isHidden{false};
};

bool extractTaskMetadata(IRegisteredTask* task, TaskMetadata& meta) {
    if (task == nullptr) {
        return false;
    }

    BSTR bstrName = nullptr;
    BSTR bstrPath = nullptr;
    VARIANT_BOOL vEnabled = VARIANT_FALSE;
    if (FAILED(task->get_Name(&bstrName)) || bstrName == nullptr) {
        return false;
    }
    meta.name = wideToUtf8(bstrName);
    SysFreeString(bstrName);

    if (SUCCEEDED(task->get_Path(&bstrPath)) && bstrPath != nullptr) {
        meta.path = wideToUtf8(bstrPath);
        SysFreeString(bstrPath);
    }
    if (SUCCEEDED(task->get_Enabled(&vEnabled))) {
        meta.enabled = (vEnabled == VARIANT_TRUE);
    }

    // Derive folder from path (e.g. "\MyTask" -> "\", "\Vendor\MyTask" -> "\Vendor")
    const size_t lastSlash = meta.path.rfind('\\');
    if (lastSlash == std::string::npos || lastSlash == 0) {
        meta.folder = "\\";
    } else {
        meta.folder = meta.path.substr(0, lastSlash);
    }

    ITaskDefinition* def = nullptr;
    if (SUCCEEDED(task->get_Definition(&def)) && def != nullptr) {
        IRegistrationInfo* regInfo = nullptr;
        if (SUCCEEDED(def->get_RegistrationInfo(&regInfo)) && regInfo != nullptr) {
            BSTR bstrAuthor = nullptr;
            if (SUCCEEDED(regInfo->get_Author(&bstrAuthor)) && bstrAuthor != nullptr) {
                meta.author = wideToUtf8(bstrAuthor);
                SysFreeString(bstrAuthor);
            }
            regInfo->Release();
        }

        IPrincipal* principal = nullptr;
        if (SUCCEEDED(def->get_Principal(&principal)) && principal != nullptr) {
            BSTR bstrUser = nullptr;
            if (SUCCEEDED(principal->get_UserId(&bstrUser)) && bstrUser != nullptr) {
                meta.principalUserId = wideToUtf8(bstrUser);
                SysFreeString(bstrUser);
            }
            principal->Release();
        }

        ITaskSettings* settings = nullptr;
        if (SUCCEEDED(def->get_Settings(&settings)) && settings != nullptr) {
            VARIANT_BOOL vHidden = VARIANT_FALSE;
            if (SUCCEEDED(settings->get_Hidden(&vHidden))) {
                meta.isHidden = (vHidden == VARIANT_TRUE);
            }
            settings->Release();
        }

        IActionCollection* actions = nullptr;
        if (SUCCEEDED(def->get_Actions(&actions)) && actions != nullptr) {
            LONG count = 0;
            if (SUCCEEDED(actions->get_Count(&count)) && count > 0) {
                IAction* action = nullptr;
                if (SUCCEEDED(actions->get_Item(1, &action)) && action != nullptr) {
                    IExecAction* execAction = nullptr;
                    if (SUCCEEDED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&execAction)))
                        && execAction != nullptr) {
                        BSTR bstrExec = nullptr;
                        BSTR bstrArgs = nullptr;
                        if (SUCCEEDED(execAction->get_Path(&bstrExec)) && bstrExec != nullptr) {
                            meta.command = wideToUtf8(bstrExec);
                            SysFreeString(bstrExec);
                        }
                        if (SUCCEEDED(execAction->get_Arguments(&bstrArgs)) && bstrArgs != nullptr) {
                            const std::string args = wideToUtf8(bstrArgs);
                            SysFreeString(bstrArgs);
                            if (!args.empty()) {
                                meta.command += " " + args;
                            }
                        }
                        execAction->Release();
                    }
                    action->Release();
                }
            }
            actions->Release();
        }
        def->Release();
    }
    return true;
}

void enumerateTaskFolderRecursive(
    ITaskFolder* folder,
    std::vector<optimizer::StartupEntry>& out,
    int depth) {
    if (folder == nullptr || depth > 4) {
        return;
    }

    BSTR bstrFolderPath = nullptr;
    std::string folderPath;
    if (SUCCEEDED(folder->get_Path(&bstrFolderPath)) && bstrFolderPath != nullptr) {
        folderPath = wideToUtf8(bstrFolderPath);
        SysFreeString(bstrFolderPath);
    }

    // Fast-skip known Microsoft/Windows system folders before descending
    if (optimizer::isSystemScheduledTask(folderPath + "\\", "", "", false)) {
        return;
    }

    IRegisteredTaskCollection* tasks = nullptr;
    if (SUCCEEDED(folder->GetTasks(0, &tasks)) && tasks != nullptr) {
        LONG count = 0;
        if (SUCCEEDED(tasks->get_Count(&count))) {
            for (LONG i = 1; i <= count; ++i) {
                IRegisteredTask* task = nullptr;
                VARIANT idx{};
                idx.vt = VT_I4;
                idx.lVal = i;
                if (FAILED(tasks->get_Item(idx, &task)) || task == nullptr) {
                    continue;
                }
                TaskMetadata meta;
                if (extractTaskMetadata(task, meta)) {
                    if (!optimizer::isSystemScheduledTask(
                            meta.path, meta.author, meta.principalUserId, meta.isHidden)) {
                        optimizer::StartupEntry entry;
                        entry.location = optimizer::StartupLocation::ScheduledTask;
                        entry.entryName = meta.name;
                        entry.taskFolder = meta.folder;
                        entry.command = meta.command.empty() ? meta.path : meta.command;
                        entry.publisher = meta.author;
                        entry.enabled = meta.enabled;
                        entry.approvalFormat = optimizer::StartupApprovalFormat::NotApplicable;
                        out.push_back(std::move(entry));
                    }
                }
                task->Release();
            }
        }
        tasks->Release();
    }

    ITaskFolderCollection* subfolders = nullptr;
    if (SUCCEEDED(folder->GetFolders(0, &subfolders)) && subfolders != nullptr) {
        LONG subCount = 0;
        if (SUCCEEDED(subfolders->get_Count(&subCount))) {
            for (LONG i = 1; i <= subCount; ++i) {
                ITaskFolder* sub = nullptr;
                VARIANT idx{};
                idx.vt = VT_I4;
                idx.lVal = i;
                if (SUCCEEDED(subfolders->get_Item(idx, &sub)) && sub != nullptr) {
                    enumerateTaskFolderRecursive(sub, out, depth + 1);
                    sub->Release();
                }
            }
        }
        subfolders->Release();
    }
}

void enumerateScheduledTasks(std::vector<optimizer::StartupEntry>& out) {
    ScopedComInit com;
    ITaskService* service = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
        reinterpret_cast<void**>(&service));
    if (FAILED(hr) || service == nullptr) {
        return;
    }

    VARIANT empty{};
    VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (SUCCEEDED(hr)) {
        ITaskFolder* rootFolder = nullptr;
        BSTR rootPath = SysAllocString(L"\\");
        if (SUCCEEDED(service->GetFolder(rootPath, &rootFolder)) && rootFolder != nullptr) {
            enumerateTaskFolderRecursive(rootFolder, out, 0);
            rootFolder->Release();
        }
        SysFreeString(rootPath);
    }
    service->Release();
}

Result<optimizer::StartupEntry> readSingleScheduledTask(std::string_view taskName) {
    if (!optimizer::isValidStartupEntryName(taskName)) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid scheduled task name",
            0,
            "win32.startup.task.name"});
    }

    ScopedComInit com;
    ITaskService* service = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
        reinterpret_cast<void**>(&service));
    if (FAILED(hr) || service == nullptr) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to initialize Task Scheduler COM service",
            static_cast<uint32_t>(hr),
            "win32.startup.task.com"});
    }

    VARIANT empty{};
    VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        service->Release();
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to connect to Task Scheduler service",
            static_cast<uint32_t>(hr),
            "win32.startup.task.connect"});
    }

    ITaskFolder* rootFolder = nullptr;
    BSTR rootPath = SysAllocString(L"\\");
    hr = service->GetFolder(rootPath, &rootFolder);
    SysFreeString(rootPath);
    if (FAILED(hr) || rootFolder == nullptr) {
        service->Release();
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to open Task Scheduler root folder",
            static_cast<uint32_t>(hr),
            "win32.startup.task.root"});
    }

    const std::wstring wideTaskName = utf8ToWide(taskName);
    BSTR bstrTaskName = SysAllocString(wideTaskName.c_str());
    IRegisteredTask* task = nullptr;
    hr = rootFolder->GetTask(bstrTaskName, &task);
    SysFreeString(bstrTaskName);
    rootFolder->Release();
    service->Release();

    if (FAILED(hr) || task == nullptr) {
        const ErrorCode code = (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == E_ACCESSDENIED)
            ? ErrorCode::AccessDenied
            : ErrorCode::NotFound;
        return Result<optimizer::StartupEntry>::err(Error{
            code,
            "Scheduled task not found in root folder",
            static_cast<uint32_t>(hr),
            "win32.startup.task.get"});
    }

    TaskMetadata meta;
    const bool ok = extractTaskMetadata(task, meta);
    task->Release();
    if (!ok) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to read scheduled task metadata",
            0,
            "win32.startup.task.meta"});
    }
    if (optimizer::isSystemScheduledTask(meta.path, meta.author, meta.principalUserId, meta.isHidden)) {
        return Result<optimizer::StartupEntry>::err(Error{
            ErrorCode::ProtectedTarget,
            "System scheduled tasks cannot be modified",
            0,
            "win32.startup.task.system"});
    }

    optimizer::StartupEntry entry;
    entry.location = optimizer::StartupLocation::ScheduledTask;
    entry.entryName = meta.name;
    entry.taskFolder = meta.folder;
    entry.command = meta.command.empty() ? meta.path : meta.command;
    entry.publisher = meta.author;
    entry.enabled = meta.enabled;
    entry.approvalFormat = optimizer::StartupApprovalFormat::NotApplicable;
    return Result<optimizer::StartupEntry>::ok(std::move(entry));
}

} // namespace

Result<std::vector<optimizer::StartupEntry>> StartupWin32Adapter::enumerateEntries() {
    std::vector<optimizer::StartupEntry> entries;
    enumerateRegistryRunKey(HKEY_CURRENT_USER, kRunSubkey, optimizer::StartupLocation::HkcuRun, entries);
    enumerateRegistryRunKey(HKEY_CURRENT_USER, kRunOnceSubkey, optimizer::StartupLocation::HkcuRunOnce, entries);
    enumerateRegistryRunKey(HKEY_LOCAL_MACHINE, kRunSubkey, optimizer::StartupLocation::HklmRun, entries);
    enumerateRegistryRunKey(HKEY_LOCAL_MACHINE, kRunOnceSubkey, optimizer::StartupLocation::HklmRunOnce, entries);
    enumerateStartupFolder(FOLDERID_Startup, optimizer::StartupLocation::UserStartupFolder, entries);
    enumerateStartupFolder(FOLDERID_CommonStartup, optimizer::StartupLocation::CommonStartupFolder, entries);
    enumerateScheduledTasks(entries);
    return Result<std::vector<optimizer::StartupEntry>>::ok(std::move(entries));
}

Result<optimizer::StartupEntry> StartupWin32Adapter::readEntry(
    optimizer::StartupLocation location,
    std::string_view entryName) {
    switch (location) {
        case optimizer::StartupLocation::HkcuRun:
            return readSingleRegistryRunEntry(HKEY_CURRENT_USER, kRunSubkey, location, entryName);
        case optimizer::StartupLocation::HkcuRunOnce:
            return readSingleRegistryRunEntry(HKEY_CURRENT_USER, kRunOnceSubkey, location, entryName);
        case optimizer::StartupLocation::HklmRun:
            return readSingleRegistryRunEntry(HKEY_LOCAL_MACHINE, kRunSubkey, location, entryName);
        case optimizer::StartupLocation::HklmRunOnce:
            return readSingleRegistryRunEntry(HKEY_LOCAL_MACHINE, kRunOnceSubkey, location, entryName);
        case optimizer::StartupLocation::UserStartupFolder:
            return readSingleStartupFolderEntry(FOLDERID_Startup, location, entryName);
        case optimizer::StartupLocation::CommonStartupFolder:
            return readSingleStartupFolderEntry(FOLDERID_CommonStartup, location, entryName);
        case optimizer::StartupLocation::ScheduledTask:
            return readSingleScheduledTask(entryName);
    }
    return Result<optimizer::StartupEntry>::err(Error{
        ErrorCode::InvalidArgument,
        "Unsupported startup location",
        0,
        "win32.startup.read"});
}

Result<void> StartupWin32Adapter::writeStartupApproved(
    optimizer::StartupLocation location,
    std::string_view entryName,
    const std::array<uint8_t, 12>& bytes) {
    if (!optimizer::isValidStartupEntryName(entryName)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid startup entry name",
            0,
            "win32.startup.write.name"});
    }
    HKEY root = nullptr;
    const wchar_t* subkey = nullptr;
    if (!resolveRegistryApprovalTarget(location, root, subkey)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Location does not support StartupApproved binary state",
            0,
            "win32.startup.write.scope"});
    }

    ScopedRegKey hKey;
    const LONG createStatus = RegCreateKeyExW(
        root, subkey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &hKey.key, nullptr);
    if (createStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(createStatus), "Failed to open StartupApproved key for write", "win32.startup.write.open"));
    }

    const std::wstring wideName = utf8ToWide(entryName);
    const LONG setStatus = RegSetValueExW(
        hKey.key,
        wideName.c_str(),
        0,
        REG_BINARY,
        bytes.data(),
        static_cast<DWORD>(bytes.size()));
    if (setStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(setStatus), "Failed to write StartupApproved value", "win32.startup.write.set"));
    }
    return Result<void>::ok();
}

Result<void> StartupWin32Adapter::deleteStartupApproved(
    optimizer::StartupLocation location,
    std::string_view entryName) {
    if (!optimizer::isValidStartupEntryName(entryName)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid startup entry name",
            0,
            "win32.startup.delete.name"});
    }
    HKEY root = nullptr;
    const wchar_t* subkey = nullptr;
    if (!resolveRegistryApprovalTarget(location, root, subkey)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Location does not support StartupApproved binary state",
            0,
            "win32.startup.delete.scope"});
    }

    ScopedRegKey hKey;
    const LONG openStatus = RegOpenKeyExW(root, subkey, 0, KEY_SET_VALUE, &hKey.key);
    if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) {
        return Result<void>::ok();
    }
    if (openStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(openStatus), "Failed to open StartupApproved key for delete", "win32.startup.delete.open"));
    }

    const std::wstring wideName = utf8ToWide(entryName);
    const LONG delStatus = RegDeleteValueW(hKey.key, wideName.c_str());
    if (delStatus == ERROR_FILE_NOT_FOUND) {
        return Result<void>::ok();
    }
    if (delStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(delStatus), "Failed to delete StartupApproved value", "win32.startup.delete.val"));
    }
    return Result<void>::ok();
}

Result<void> StartupWin32Adapter::setScheduledTaskEnabled(
    std::string_view taskName,
    bool enabled) {
    if (!optimizer::isValidStartupEntryName(taskName)) {
        return Result<void>::err(Error{
            ErrorCode::InvalidArgument,
            "Invalid scheduled task name",
            0,
            "win32.startup.task.toggle.name"});
    }

    ScopedComInit com;
    ITaskService* service = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
        reinterpret_cast<void**>(&service));
    if (FAILED(hr) || service == nullptr) {
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to initialize Task Scheduler COM service",
            static_cast<uint32_t>(hr),
            "win32.startup.task.toggle.com"});
    }

    VARIANT empty{};
    VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        service->Release();
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to connect to Task Scheduler",
            static_cast<uint32_t>(hr),
            "win32.startup.task.toggle.connect"});
    }

    ITaskFolder* rootFolder = nullptr;
    BSTR rootPath = SysAllocString(L"\\");
    hr = service->GetFolder(rootPath, &rootFolder);
    SysFreeString(rootPath);
    if (FAILED(hr) || rootFolder == nullptr) {
        service->Release();
        return Result<void>::err(Error{
            ErrorCode::SystemApiFailed,
            "Failed to open Task Scheduler root folder",
            static_cast<uint32_t>(hr),
            "win32.startup.task.toggle.root"});
    }

    const std::wstring wideName = utf8ToWide(taskName);
    BSTR bstrName = SysAllocString(wideName.c_str());
    IRegisteredTask* task = nullptr;
    hr = rootFolder->GetTask(bstrName, &task);
    SysFreeString(bstrName);
    rootFolder->Release();
    service->Release();

    if (FAILED(hr) || task == nullptr) {
        const ErrorCode code = (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == E_ACCESSDENIED)
            ? ErrorCode::AccessDenied
            : ErrorCode::NotFound;
        return Result<void>::err(Error{
            code,
            "Scheduled task not found",
            static_cast<uint32_t>(hr),
            "win32.startup.task.toggle.get"});
    }

    TaskMetadata meta;
    if (!extractTaskMetadata(task, meta)
        || optimizer::isSystemScheduledTask(meta.path, meta.author, meta.principalUserId, meta.isHidden)) {
        task->Release();
        return Result<void>::err(Error{
            ErrorCode::ProtectedTarget,
            "Refusing to modify system scheduled task",
            0,
            "win32.startup.task.toggle.system"});
    }

    hr = task->put_Enabled(enabled ? VARIANT_TRUE : VARIANT_FALSE);
    task->Release();
    if (FAILED(hr)) {
        const ErrorCode code = (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == E_ACCESSDENIED)
            ? ErrorCode::AccessDenied
            : ErrorCode::SystemApiFailed;
        return Result<void>::err(Error{
            code,
            "Failed to update scheduled task enabled state",
            static_cast<uint32_t>(hr),
            "win32.startup.task.toggle.put"});
    }
    return Result<void>::ok();
}

uint64_t StartupWin32Adapter::currentUtcFileTime() const noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    return ui.QuadPart;
}

Result<StartupWin32Adapter::RawApprovalReadResult> StartupWin32Adapter::readApprovalFromHkcuSubkey(
    std::wstring_view subkeyPath,
    std::string_view valueName) {
    return readApprovalFromKey(HKEY_CURRENT_USER, subkeyPath, valueName);
}

Result<void> StartupWin32Adapter::writeApprovalToHkcuSubkey(
    std::wstring_view subkeyPath,
    std::string_view valueName,
    const std::array<uint8_t, 12>& bytes) {
    ScopedRegKey hKey;
    const std::wstring subkey(subkeyPath);
    const LONG status = RegCreateKeyExW(
        HKEY_CURRENT_USER, subkey.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &hKey.key, nullptr);
    if (status != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(status), "Failed to open test HKCU subkey", "win32.startup.test.open"));
    }
    const std::wstring wideName = utf8ToWide(valueName);
    const LONG setStatus = RegSetValueExW(
        hKey.key, wideName.c_str(), 0, REG_BINARY, bytes.data(), static_cast<DWORD>(bytes.size()));
    if (setStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(setStatus), "Failed to write test HKCU StartupApproved", "win32.startup.test.set"));
    }
    return Result<void>::ok();
}

Result<void> StartupWin32Adapter::deleteApprovalFromHkcuSubkey(
    std::wstring_view subkeyPath,
    std::string_view valueName) {
    ScopedRegKey hKey;
    const std::wstring subkey(subkeyPath);
    const LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0, KEY_SET_VALUE, &hKey.key);
    if (status == ERROR_FILE_NOT_FOUND) {
        return Result<void>::ok();
    }
    if (status != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(status), "Failed to open test HKCU subkey for delete", "win32.startup.test.del_open"));
    }
    const std::wstring wideName = utf8ToWide(valueName);
    const LONG delStatus = RegDeleteValueW(hKey.key, wideName.c_str());
    if (delStatus == ERROR_FILE_NOT_FOUND) {
        return Result<void>::ok();
    }
    if (delStatus != ERROR_SUCCESS) {
        return Result<void>::err(
            mapWin32Error(static_cast<DWORD>(delStatus), "Failed to delete test HKCU StartupApproved", "win32.startup.test.del"));
    }
    return Result<void>::ok();
}

} // namespace lcc::platform::win32
