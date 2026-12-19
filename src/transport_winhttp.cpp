/*
 * Built-in transport over WinHTTP, used on Windows.
 *
 * WinHTTP only speaks http and https, so a redirect to any other scheme
 * fails. It uses the system's certificate store and, unless config.proxy is
 * set, the system's proxy settings.
 */
#include "internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_ALL
#define WINHTTP_DECOMPRESSION_FLAG_ALL 0x00000003
#endif

namespace mmrl {
namespace {

struct HandleCloser {
    void operator()(void *h) const {
        if (h) WinHttpCloseHandle(static_cast<HINTERNET>(h));
    }
};
using Handle = std::unique_ptr<void, HandleCloser>;

std::wstring widen(const std::string &s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

std::string narrow(const wchar_t *s, std::size_t len) {
    if (len == 0) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(len), &out[0], n, nullptr, nullptr);
    return out;
}

mmrl_status failed(mmrl_fetch_sink *sink, const char *step) {
    DWORD code = GetLastError();
    std::string message = std::string(step) + " failed (WinHTTP error " + std::to_string(code) + ")";
    if (code == ERROR_WINHTTP_TIMEOUT) message = "the request timed out";
    else if (code == ERROR_WINHTTP_NAME_NOT_RESOLVED) message = "the host name could not be resolved";
    else if (code == ERROR_WINHTTP_CANNOT_CONNECT) message = "could not connect to the server";
    else if (code == ERROR_WINHTTP_REDIRECT_FAILED) message = "a redirect could not be followed";
    else if (code == ERROR_WINHTTP_SECURE_FAILURE) message = "the TLS connection failed";
    mmrl_fetch_sink_set_error(sink, message.c_str());
    return MMRL_ERR_FETCH;
}

/*
 * Enforces the whole-request timeout. WinHTTP's own timeouts apply to each
 * step and are not always honoured while waiting for response headers, so
 * once the deadline passes this closes the request handle, which makes any
 * WinHTTP call blocked on it return. Declare it after the Handle it guards:
 * its destructor runs first, joins the timer thread and, if the timer fired,
 * releases the Handle so it is not closed twice.
 */
class Watchdog {
public:
    Watchdog(Handle &request, unsigned long timeout_ms) : request_(request) {
        if (timeout_ms == 0) return;
        HINTERNET target = static_cast<HINTERNET>(request.get());
        thread_ = std::thread([this, target, timeout_ms] {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return done_; })) {
                fired_ = true;
                WinHttpCloseHandle(target);
            }
        });
    }
    ~Watchdog() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        if (fired_) request_.release();
    }
    Watchdog(const Watchdog &) = delete;
    Watchdog &operator=(const Watchdog &) = delete;
    bool fired() const { return fired_; }

private:
    Handle &request_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool done_ = false;
    std::atomic<bool> fired_{false};
    std::thread thread_;
};

/* Strips "http://" from a proxy URL; WinHTTP wants "host:port". */
std::wstring proxy_name(const std::string &proxy) {
    std::string p = proxy;
    const std::string prefix = "http://";
    if (p.size() > prefix.size() && _strnicmp(p.c_str(), prefix.c_str(), prefix.size()) == 0) p = p.substr(prefix.size());
    while (!p.empty() && p.back() == '/') p.pop_back();
    return widen(p);
}


/* "host" or "host:port" of the request's URL (after redirects), as the Host header WinHTTP sends. */
std::string host_header(HINTERNET request) {
    DWORD url_size = 0;
    WinHttpQueryOption(request, WINHTTP_OPTION_URL, nullptr, &url_size);
    if (url_size == 0) return {};
    std::vector<wchar_t> url(url_size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryOption(request, WINHTTP_OPTION_URL, url.data(), &url_size)) return {};
    URL_COMPONENTS parts;
    ZeroMemory(&parts, sizeof parts);
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.data(), 0, 0, &parts) || !parts.lpszHostName) return {};
    std::string host = narrow(parts.lpszHostName, parts.dwHostNameLength);
    bool default_port = (parts.nScheme == INTERNET_SCHEME_HTTPS && parts.nPort == 443) ||
                        (parts.nScheme == INTERNET_SCHEME_HTTP && parts.nPort == 80);
    if (!default_port) host += ":" + std::to_string(parts.nPort);
    return host;
}

/* WinHTTP adds Host when it sends a request but leaves it out of the request headers it reports. */
void add_host_line(std::string &block, const std::string &host) {
    std::size_t pos = block.find("\r\n");
    if (pos == std::string::npos) return;
    for (std::size_t at = pos; at != std::string::npos && at + 2 < block.size(); at = block.find("\r\n", at + 2)) {
        if (_strnicmp(block.c_str() + at + 2, "host:", 5) == 0) return;
    }
    block.insert(pos + 2, "Host: " + host + "\r\n");
}

}  // namespace

namespace {

struct CertDeleter {
    void operator()(PCCERT_CONTEXT c) const {
        if (c) CertFreeCertificateContext(c);
    }
};
struct StoreDeleter {
    void operator()(HCERTSTORE s) const {
        if (s) CertCloseStore(s, 0);
    }
};
using CertPtr = std::unique_ptr<const CERT_CONTEXT, CertDeleter>;
using StorePtr = std::unique_ptr<void, StoreDeleter>;

/*
 * The client certificate for --client-certificate. Windows keeps private keys in its own stores, so a PEM
 * certificate is looked up in the user's Personal store, where its key must be installed, and a PKCS#12
 * file (.pfx or .p12) is opened with the password. A separate key file cannot be used here.
 */
CertPtr load_client_certificate(const TransportConfig &config, StorePtr &keep_store) {
    std::ifstream in(std::filesystem::path(widen(*config.client_certificate)), std::ios::binary);
    if (!in) return nullptr;
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t begin = data.find("-----BEGIN CERTIFICATE-----");
    if (begin != std::string::npos) {
        if (config.client_certificate_key && *config.client_certificate_key != *config.client_certificate) return nullptr;
        const std::size_t end_marker = data.find("-----END CERTIFICATE-----", begin);
        if (end_marker == std::string::npos) return nullptr;
        const std::string block = data.substr(begin, end_marker + 25 - begin);
        DWORD size = 0;
        if (!CryptStringToBinaryA(block.c_str(), static_cast<DWORD>(block.size()), CRYPT_STRING_BASE64HEADER, nullptr,
                                  &size, nullptr, nullptr)) {
            return nullptr;
        }
        std::vector<BYTE> der(size);
        if (!CryptStringToBinaryA(block.c_str(), static_cast<DWORD>(block.size()), CRYPT_STRING_BASE64HEADER, der.data(),
                                  &size, nullptr, nullptr)) {
            return nullptr;
        }
        CertPtr given(CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, der.data(), size));
        if (!given) return nullptr;
        StorePtr store(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                                     CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_READONLY_FLAG, L"MY"));
        if (!store) return nullptr;
        CertPtr installed(CertFindCertificateInStore(store.get(), X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0,
                                                     CERT_FIND_EXISTING, given.get(), nullptr));
        if (!installed) return nullptr;
        DWORD key_size = 0;
        if (!CertGetCertificateContextProperty(installed.get(), CERT_KEY_PROV_INFO_PROP_ID, nullptr, &key_size)) {
            return nullptr;
        }
        keep_store = std::move(store);
        return installed;
    }
    CRYPT_DATA_BLOB blob;
    blob.cbData = static_cast<DWORD>(data.size());
    blob.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(data.data()));
    if (!PFXIsPFXBlob(&blob)) return nullptr;
    const std::wstring password = config.client_certificate_password ? widen(*config.client_certificate_password) : L"";
    StorePtr store(PFXImportCertStore(&blob, password.c_str(), PKCS12_NO_PERSIST_KEY));
    if (!store) return nullptr;
    PCCERT_CONTEXT found = nullptr;
    while ((found = CertEnumCertificatesInStore(store.get(), found)) != nullptr) {
        DWORD key_size = 0;
        if (CertGetCertificateContextProperty(found, CERT_KEY_CONTEXT_PROP_ID, nullptr, &key_size) ||
            CertGetCertificateContextProperty(found, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &key_size) ||
            CertGetCertificateContextProperty(found, CERT_NCRYPT_KEY_HANDLE_PROP_ID, nullptr, &key_size)) {
            CertPtr chosen(CertDuplicateCertificateContext(found));
            CertFreeCertificateContext(found);
            keep_store = std::move(store);
            return chosen;
        }
    }
    return nullptr;
}

}  // namespace

bool builtin_transport_available() { return true; }
bool builtin_transport_binds_source_address() { return false; }

mmrl_status builtin_fetch(void *user_data, const char *url, mmrl_fetch_sink *sink) {
    const auto *config = static_cast<const TransportConfig *>(user_data);
    if (!config || !url || !sink) return MMRL_ERR_INVALID_ARGUMENT;
    try {
        std::wstring agent = widen(config->user_agent);
        Handle session;
        if (!config->proxy) {
            session.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                      WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session) {
                session.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                          WINHTTP_NO_PROXY_BYPASS, 0));
            }
        } else if (config->proxy->empty()) {
            session.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                      WINHTTP_NO_PROXY_BYPASS, 0));
        } else {
            std::wstring proxy = proxy_name(*config->proxy);
            session.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.c_str(),
                                      WINHTTP_NO_PROXY_BYPASS, 0));
        }
        if (!session) return failed(sink, "WinHttpOpen");

        /* Downloads have no whole-request limit; each step gets the stall timeout instead. */
        unsigned long step_ms = config->stall_timeout_ms ? config->stall_timeout_ms : config->timeout_ms;
        int timeout = step_ms > 0x7fffffffUL ? 0x7fffffff : static_cast<int>(step_ms);
        WinHttpSetTimeouts(session.get(), timeout, timeout, timeout, timeout);
        bool own_encoding = false;
        for (const auto &header : sink->request_headers) {
            if (_stricmp(header.first.c_str(), "accept-encoding") == 0) own_encoding = true;
        }
        if (!own_encoding) {
            DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(session.get(), WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof decompression); /* Windows 8.1+. */
        }
        /* TLS 1.2 or later, as yt-dlp asks of Python's ssl module. Older Windows without TLS 1.3 takes 1.2 alone. */
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
        }
        DWORD redirects = config->max_redirects;
        WinHttpSetOption(session.get(), WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof redirects);

        std::wstring wide_url = widen(url);
        URL_COMPONENTS parts;
        ZeroMemory(&parts, sizeof parts);
        parts.dwStructSize = sizeof parts;
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        parts.dwUrlPathLength = static_cast<DWORD>(-1);
        parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        parts.dwSchemeLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(wide_url.c_str(), 0, 0, &parts)) return failed(sink, "WinHttpCrackUrl");
        std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.lpszExtraInfo && parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        if (path.empty()) path = L"/";
        bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;

        Handle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
        if (!connection) return failed(sink, "WinHttpConnect");

        std::wstring method = widen(sink->method);
        DWORD flags = WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY | (secure ? WINHTTP_FLAG_SECURE : 0);
        Handle request(WinHttpOpenRequest(connection.get(), method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!request) return failed(sink, "WinHttpOpenRequest");
        /* The library keeps the cookies, and follows redirects itself when it asked for them one at a time. */
        DWORD no_cookies = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &no_cookies, sizeof no_cookies);
        if (!sink->follow_redirects) {
            DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
        }
        /* WinHttpSetTimeouts does not cover waiting for the response headers. */
        DWORD response_timeout = static_cast<DWORD>(timeout);
        WinHttpSetOption(request.get(), WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &response_timeout, sizeof response_timeout);
        WinHttpSetTimeouts(request.get(), timeout, timeout, timeout, timeout);
        /* Set on plain http requests too, for a redirect to https; there the call does nothing. */
        if (!config->verify_certificates) {
            DWORD ignore = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                           SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
            WinHttpSetOption(request.get(), WINHTTP_OPTION_SECURITY_FLAGS, &ignore, sizeof ignore);
        }
        StorePtr client_store;
        CertPtr client_cert;
        if (config->client_certificate) {
            client_cert = load_client_certificate(*config, client_store);
            if (!client_cert) {
                mmrl_fetch_sink_set_error(sink, "Unable to load client certificate");
                return MMRL_ERR_FETCH;
            }
            WinHttpSetOption(request.get(), WINHTTP_OPTION_CLIENT_CERT_CONTEXT, const_cast<CERT_CONTEXT *>(client_cert.get()),
                             sizeof(CERT_CONTEXT));
        }
        Watchdog watchdog(request, config->stall_timeout_ms ? 0 : config->timeout_ms);
        auto fail = [&](const char *step) {
            if (watchdog.fired()) {
                mmrl_fetch_sink_set_error(sink, "the request timed out");
                return MMRL_ERR_FETCH;
            }
            return failed(sink, step);
        };

        if (!sink->request_headers.empty()) {
            std::string block;
            for (const auto &header : sink->request_headers) block += header.first + ": " + header.second + "\r\n";
            std::wstring wide = widen(block);
            if (!WinHttpAddRequestHeaders(request.get(), wide.c_str(), static_cast<DWORD>(-1L),
                                          WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
                return fail("WinHttpAddRequestHeaders");
            }
        }

        LPVOID body = sink->request_body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(sink->request_body.data());
        DWORD body_size = static_cast<DWORD>(sink->request_body.size());
        if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, body, body_size, body_size, 0)) {
            return fail("WinHttpSendRequest");
        }
        if (!WinHttpReceiveResponse(request.get(), nullptr)) return fail("WinHttpReceiveResponse");

        DWORD code = 0;
        DWORD size = sizeof code;
        if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX)) {
            return fail("WinHttpQueryHeaders");
        }
        mmrl_fetch_sink_set_status(sink, static_cast<int>(code));

        /* The raw header block of the request (as sent) or of the response. */
        auto raw_headers = [&](DWORD flags, std::string &text) {
            DWORD raw_size = 0;
            WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF | flags, WINHTTP_HEADER_NAME_BY_INDEX,
                                WINHTTP_NO_OUTPUT_BUFFER, &raw_size, WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || raw_size == 0) return false;
            std::vector<wchar_t> raw(raw_size / sizeof(wchar_t) + 1, L'\0');
            if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF | flags, WINHTTP_HEADER_NAME_BY_INDEX,
                                     raw.data(), &raw_size, WINHTTP_NO_HEADER_INDEX)) {
                return false;
            }
            text = narrow(raw.data(), raw_size / sizeof(wchar_t));
            while (!text.empty() && text.back() == '\0') text.pop_back();
            return true;
        };
        if (config->traffic) {
            std::string sent;
            if (raw_headers(WINHTTP_QUERY_FLAG_REQUEST_HEADERS, sent)) {
                std::string host = host_header(request.get());
                if (!host.empty()) add_host_line(sent, host);
                trace_sent(*config, sent + sink->request_body);
            }
        }
        {
            std::string text;
            if (raw_headers(0, text)) {
                if (config->traffic) trace_reply(*config, text);
                std::size_t pos = text.find("\r\n"); /* Skip the status line. */
                while (pos != std::string::npos && pos + 2 < text.size()) {
                    std::size_t start = pos + 2;
                    std::size_t end = text.find("\r\n", start);
                    std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
                    std::size_t colon = line.find(':');
                    if (colon != std::string::npos && colon > 0) {
                        std::string name = line.substr(0, colon);
                        std::string value = line.substr(colon + 1);
                        mmrl_fetch_sink_add_header(sink, name.c_str(), value.c_str());
                    }
                    pos = end;
                }
            }
        }

        DWORD url_size = 0;
        WinHttpQueryOption(request.get(), WINHTTP_OPTION_URL, nullptr, &url_size);
        if (url_size > 0) {
            std::vector<wchar_t> final_url(url_size / sizeof(wchar_t) + 1, L'\0');
            if (WinHttpQueryOption(request.get(), WINHTTP_OPTION_URL, final_url.data(), &url_size)) {
                std::string narrow_url = narrow(final_url.data(), url_size / sizeof(wchar_t));
                while (!narrow_url.empty() && narrow_url.back() == '\0') narrow_url.pop_back();
                mmrl_fetch_sink_set_final_url(sink, narrow_url.c_str());
            }
        }

        if (sink->method == "HEAD") return watchdog.fired() ? fail("WinHttpReceiveResponse") : MMRL_OK;
        std::vector<char> buffer(64 * 1024);
        for (;;) {
            DWORD read = 0;
            if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
                return fail("WinHttpReadData");
            }
            if (read == 0) break;
            mmrl_status status = mmrl_fetch_sink_write(sink, buffer.data(), read);
            if (status != MMRL_OK) return status;
        }
        return watchdog.fired() ? fail("WinHttpReadData") : MMRL_OK;
    } catch (const std::bad_alloc &) {
        return MMRL_ERR_OUT_OF_MEMORY;
    }
}

}  // namespace mmrl
