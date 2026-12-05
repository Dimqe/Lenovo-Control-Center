#include "TrustVerifierCache.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lcc::platform::win32 {

namespace {

[[nodiscard]] std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

[[nodiscard]] std::string wideToUtf8(const wchar_t* wstr) {
    if (wstr == nullptr || *wstr == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    (void)WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

[[nodiscard]] uint64_t queryFileLastWriteTime(const std::string& exePath) {
    const std::wstring wPath = utf8ToWide(exePath);
    if (wPath.empty()) {
        return 0;
    }
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(wPath.c_str(), GetFileExInfoStandard, &attr)) {
        return 0;
    }
    return (static_cast<uint64_t>(attr.ftLastWriteTime.dwHighDateTime) << 32u)
        | static_cast<uint64_t>(attr.ftLastWriteTime.dwLowDateTime);
}

[[nodiscard]] std::string extractPublisherName(const std::wstring& wPath) {
    HCERTSTORE hStore = nullptr;
    HCRYPTMSG hMsg = nullptr;
    DWORD encoding = 0;
    DWORD contentType = 0;
    DWORD formatType = 0;
    constexpr DWORD kPkcs7SignedEmbedded = 1u << 10u; // CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBEDDED
    if (!CryptQueryObject(
            CERT_QUERY_OBJECT_FILE,
            wPath.c_str(),
            kPkcs7SignedEmbedded,
            CERT_QUERY_FORMAT_FLAG_BINARY,
            0,
            &encoding,
            &contentType,
            &formatType,
            &hStore,
            &hMsg,
            nullptr)) {
        return {};
    }

    std::string publisher;
    DWORD signerInfoSize = 0;
    if (CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signerInfoSize)
        && signerInfoSize > 0) {
        std::vector<uint8_t> buf(signerInfoSize);
        if (CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, buf.data(), &signerInfoSize)) {
            const auto* signerInfo = reinterpret_cast<const CMSG_SIGNER_INFO*>(buf.data());
            CERT_INFO certInfo{};
            certInfo.Issuer = signerInfo->Issuer;
            certInfo.SerialNumber = signerInfo->SerialNumber;
            PCCERT_CONTEXT pCert = CertFindCertificateInStore(
                hStore,
                X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                0,
                CERT_FIND_SUBJECT_CERT,
                &certInfo,
                nullptr);
            if (pCert != nullptr) {
                wchar_t nameBuf[256]{};
                if (CertGetNameStringW(
                        pCert,
                        CERT_NAME_SIMPLE_DISPLAY_TYPE,
                        0,
                        nullptr,
                        nameBuf,
                        static_cast<DWORD>(std::size(nameBuf))) > 1) {
                    publisher = wideToUtf8(nameBuf);
                }
                CertFreeCertificateContext(pCert);
            }
        }
    }

    if (hStore != nullptr) CertCloseStore(hStore, 0);
    if (hMsg != nullptr) CryptMsgClose(hMsg);
    return publisher;
}

[[nodiscard]] processes::TrustLookupResult verifyWithWinVerifyTrust(const std::string& exePath) {
    processes::TrustLookupResult out;
    const std::wstring wPath = utf8ToWide(exePath);
    if (wPath.empty()) {
        out.status = SignatureStatus::VerificationError;
        return out;
    }

    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(WINTRUST_FILE_INFO);
    fileInfo.pcwszFilePath = wPath.c_str();

    WINTRUST_DATA trustData{};
    trustData.cbStruct = sizeof(WINTRUST_DATA);
    trustData.dwUIChoice = WTD_UI_NONE;
    trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
    trustData.dwUnionChoice = WTD_CHOICE_FILE;
    trustData.pFile = &fileInfo;
    trustData.dwStateAction = WTD_STATEACTION_VERIFY;
    trustData.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(nullptr, &action, &trustData);

    trustData.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)WinVerifyTrust(nullptr, &action, &trustData);

    if (status == ERROR_SUCCESS) {
        out.status = SignatureStatus::ValidTrusted;
        out.publisher = extractPublisherName(wPath);
    } else if (status == TRUST_E_NOSIGNATURE || status == TRUST_E_SUBJECT_FORM_UNKNOWN) {
        out.status = SignatureStatus::Unsigned;
    } else if (status == TRUST_E_EXPLICIT_DISTRUST
               || status == CRYPT_E_SECURITY_SETTINGS
               || status == CERT_E_UNTRUSTEDROOT
               || status == CERT_E_EXPIRED
               || status == TRUST_E_BAD_DIGEST) {
        out.status = SignatureStatus::InvalidOrUntrusted;
        out.publisher = extractPublisherName(wPath);
    } else {
        out.status = SignatureStatus::VerificationError;
    }
    return out;
}

} // namespace

struct TrustVerifierCache::Impl {
    struct CacheEntry {
        uint64_t lastWriteTime{0};
        processes::TrustLookupResult result;
    };

    struct PendingItem {
        std::string exePath;
        uint64_t lastWriteTime{0};
    };

    Impl(LastWriteTimeFn lwFn, VerifierFn verFn)
        : lastWriteFn(std::move(lwFn))
        , verifierFn(std::move(verFn)) {
        worker = std::jthread([this](std::stop_token st) { runLoop(st); });
    }

    ~Impl() {
        stop();
    }

    void stop() {
        if (worker.joinable()) {
            worker.request_stop();
            cv.notify_all();
            worker.join();
        }
    }

    void runLoop(std::stop_token stopToken) {
        while (!stopToken.stop_requested()) {
            PendingItem item;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, stopToken, [this]() { return !queue.empty(); });
                if (stopToken.stop_requested() || queue.empty()) {
                    break;
                }
                item = std::move(queue.front());
                queue.pop_front();
            }

            processes::TrustLookupResult res;
            if (verifierFn) {
                res = verifierFn(item.exePath);
            }

            {
                std::scoped_lock lock(mutex);
                cache[item.exePath] = CacheEntry{item.lastWriteTime, std::move(res)};
                inFlight.erase(item.exePath);
            }
        }
    }

    LastWriteTimeFn lastWriteFn;
    VerifierFn verifierFn;

    mutable std::mutex mutex;
    std::condition_variable_any cv;
    std::unordered_map<std::string, CacheEntry> cache;
    std::deque<PendingItem> queue;
    std::unordered_set<std::string> inFlight;
    std::jthread worker;
};

TrustVerifierCache::TrustVerifierCache()
    : impl_(std::make_unique<Impl>(&queryFileLastWriteTime, &verifyWithWinVerifyTrust)) {}

TrustVerifierCache::TrustVerifierCache(LastWriteTimeFn lastWriteFn, VerifierFn verifierFn)
    : impl_(std::make_unique<Impl>(std::move(lastWriteFn), std::move(verifierFn))) {}

TrustVerifierCache::~TrustVerifierCache() = default;

processes::TrustLookupResult TrustVerifierCache::lookupOrEnqueue(const std::string& exePath) {
    if (exePath.empty()) {
        return {};
    }

    const uint64_t mtime = impl_->lastWriteFn ? impl_->lastWriteFn(exePath) : 0;

    std::scoped_lock lock(impl_->mutex);
    const auto it = impl_->cache.find(exePath);
    if (it != impl_->cache.end() && it->second.lastWriteTime == mtime) {
        return it->second.result;
    }

    if (!impl_->inFlight.contains(exePath)) {
        impl_->inFlight.insert(exePath);
        impl_->queue.push_back(Impl::PendingItem{exePath, mtime});
        impl_->cv.notify_one();
    }

    return processes::TrustLookupResult{SignatureStatus::Unknown, {}};
}

void TrustVerifierCache::stop() {
    impl_->stop();
}

size_t TrustVerifierCache::cachedEntryCount() const {
    std::scoped_lock lock(impl_->mutex);
    return impl_->cache.size();
}

} // namespace lcc::platform::win32
