/*
 * Built-in transport tests against a small HTTP server on 127.0.0.1.
 * Exits with 77 (skipped) when the library has no built-in transport.
 */
#include "mmrl/mmrl.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
#define CLOSE_SOCKET closesocket
static const socket_t kBadSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int socket_t;
#define CLOSE_SOCKET close
static const socket_t kBadSocket = -1;
#endif

#ifndef MMRL_TEST_FIXTURES
#error "MMRL_TEST_FIXTURES must point at tests/fixtures"
#endif

static int failures = 0;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

namespace {

std::atomic<bool> g_stop{false};

void send_all(socket_t s, const std::string &data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        int chunk = static_cast<int>(data.size() - sent > 65536 ? 65536 : data.size() - sent);
#ifdef MSG_NOSIGNAL
        int n = static_cast<int>(send(s, data.data() + sent, chunk, MSG_NOSIGNAL));
#else
        int n = static_cast<int>(send(s, data.data() + sent, chunk, 0));
#endif
        if (n <= 0) return;
        sent += static_cast<std::size_t>(n);
    }
}

struct Request {
    std::string method, path, headers, body;
};

bool read_request(socket_t s, Request &req) {
    std::string data;
    char buf[4096];
    std::size_t header_end;
    while ((header_end = data.find("\r\n\r\n")) == std::string::npos) {
        int n = static_cast<int>(recv(s, buf, sizeof buf, 0));
        if (n <= 0 || data.size() > 65536) return false;
        data.append(buf, static_cast<std::size_t>(n));
    }
    std::string head = data.substr(0, header_end);
    std::size_t sp1 = head.find(' ');
    std::size_t sp2 = head.find(' ', sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos) return false;
    req.method = head.substr(0, sp1);
    req.path = head.substr(sp1 + 1, sp2 - sp1 - 1);
    req.headers = head;
    std::size_t length = 0;
    std::string lower = head;
    for (char &c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    std::size_t cl = lower.find("\r\ncontent-length:");
    if (cl != std::string::npos) length = std::strtoul(head.c_str() + cl + 17, nullptr, 10);
    req.body = data.substr(header_end + 4);
    while (req.body.size() < length) {
        int n = static_cast<int>(recv(s, buf, sizeof buf, 0));
        if (n <= 0) return false;
        req.body.append(buf, static_cast<std::size_t>(n));
    }
    return true;
}

std::string header_value(const Request &req, const char *name) {
    std::string lower = req.headers;
    for (char &c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    std::string key = std::string("\r\n") + name + ":";
    std::size_t at = lower.find(key);
    if (at == std::string::npos) return "";
    std::size_t start = at + key.size();
    std::size_t end = req.headers.find("\r\n", start);
    std::string v = req.headers.substr(start, end - start);
    while (!v.empty() && v.front() == ' ') v.erase(0, 1);
    return v;
}

std::string response(int status, const char *reason, const std::string &extra_headers, const std::string &body) {
    return "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n" + extra_headers +
           "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

std::string g_peer; /* The address the request came from. The server takes one request at a time. */

void handle(socket_t s) {
    Request req;
    if (!read_request(s, req)) return;
    const std::string &p = req.path;
    std::string out;
    if (p == "/hello") {
        out = response(200, "OK", "Content-Type: text/html; charset=utf-8\r\nX-Multi: a\r\nX-Multi: b\r\n", "hello world");
    } else if (p == "/peer") {
        out = response(200, "OK", "Content-Type: text/plain\r\n", g_peer);
    } else if (p == "/redirect") {
        out = response(302, "Found", "Location: /hello\r\n", "");
    } else if (p == "/redirect-file") {
        out = response(302, "Found", "Location: file:///etc/hosts\r\n", "");
    } else if (p == "/set-cookie") {
        out = response(302, "Found", "Set-Cookie: a=1; Path=/\r\nSet-Cookie: b=2; Path=/cookies\r\nLocation: /cookies/echo\r\n", "");
    } else if (p == "/post-303" || p == "/post-307") {
        out = response(p == "/post-303" ? 303 : 307, "Redirect", "Location: /cookies/echo\r\n", "");
    } else if (p.compare(0, 9, "/cookies/") == 0) {
        out = response(200, "OK", "Content-Type: text/plain\r\n",
                       req.method + "," + header_value(req, "cookie") + "," + header_value(req, "content-type") + "," + req.body);
    } else if (p == "/loop") {
        out = response(302, "Found", "Location: /loop\r\n", "");
    } else if (p == "/big") {
        out = response(200, "OK", "Content-Type: application/octet-stream\r\n", std::string(1024 * 1024, 'x'));
    } else if (p == "/echo") {
        out = response(200, "OK", "Content-Type: text/plain\r\n",
                       req.method + "," + header_value(req, "x-test") + "," + header_value(req, "user-agent") + "," + req.body);
    } else if (p == "/slow") {
        std::this_thread::sleep_for(std::chrono::milliseconds(4000));
        out = response(200, "OK", "", "late");
    } else if (p == "/page.html") {
        out = response(200, "OK", "Content-Type: text/html\r\n",
                       "<html><head><title>Loopback page</title></head><body><video src=\"/media/a.mp4\"></video></body></html>");
    } else if (p == "/media/a.mp4") {
        out = response(200, "OK", "Content-Type: video/mp4\r\n", std::string(256, '\0'));
    } else {
        out = response(404, "Not Found", "Content-Type: text/plain\r\n", "missing");
    }
    send_all(s, out);
}

void serve(socket_t listener) {
    while (!g_stop.load()) {
        sockaddr_in from;
        socklen_t from_len = sizeof from;
        socket_t client = accept(listener, reinterpret_cast<sockaddr *>(&from), &from_len);
        if (client == kBadSocket) continue;
        char text[INET_ADDRSTRLEN] = {0};
        g_peer = inet_ntop(AF_INET, &from.sin_addr, text, sizeof text) ? text : "?";
        if (!g_stop.load()) handle(client);
#ifdef _WIN32
        shutdown(client, SD_SEND);
#else
        shutdown(client, SHUT_WR);
#endif
        CLOSE_SOCKET(client);
    }
}

std::string g_base;

/* --print-traffic lines, as the transport writes them. */
struct Traffic {
    std::mutex mutex;
    std::vector<std::string> lines;
};

void on_traffic(void *user, const char *line) {
    auto *t = static_cast<Traffic *>(user);
    std::lock_guard<std::mutex> lock(t->mutex);
    t->lines.push_back(line ? line : "");
}

bool starts_with(const std::string &text, const std::string &prefix) { return text.compare(0, prefix.size(), prefix) == 0; }

bool ends_with(const std::string &text, const std::string &suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/* The index of the first line at or after from that starts with prefix, or -1. */
long find_line(const Traffic &t, std::size_t from, const std::string &prefix) {
    for (std::size_t i = from; i < t.lines.size(); ++i) {
        if (starts_with(t.lines[i], prefix)) return static_cast<long>(i);
    }
    return -1;
}

mmrl_instance *create(const char *adapters, unsigned long timeout_ms, std::size_t max_response_bytes,
                      Traffic *traffic = nullptr, const std::function<void(mmrl_config &)> &tweak = nullptr,
                      mmrl_status expected = MMRL_OK) {
    std::string dir = std::string(MMRL_TEST_FIXTURES) + "/" + adapters;
    mmrl_config config;
    mmrl_config_init(&config);
    config.adapter_dir = dir.c_str();
    config.user_agent = "mmrl-test/1";
    config.proxy = ""; /* Straight to 127.0.0.1, whatever the environment says. */
    config.timeout_ms = timeout_ms;
    config.max_redirects = 5;
    config.max_response_bytes = max_response_bytes;
    if (traffic) {
        config.traffic = on_traffic;
        config.traffic_user_data = traffic;
    }
    if (tweak) tweak(config);
    mmrl_instance *instance = nullptr;
    mmrl_status status = mmrl_create(&config, &instance);
    if (status != expected) {
        std::fprintf(stderr, "mmrl_create failed: %s: %s\n", mmrl_status_string(status), mmrl_last_create_error());
        ++failures;
    }
    return instance;
}

/* Discovers g_base + path; returns the title, or "" with status set. */
std::string discover(mmrl_instance *instance, const std::string &path, mmrl_status expected) {
    std::string url = g_base + path;
    mmrl_result *result = nullptr;
    mmrl_status status = mmrl_discover(instance, url.c_str(), &result);
    if (status != expected) {
        std::fprintf(stderr, "%s: got %s, expected %s (%s)\n", url.c_str(), mmrl_status_string(status),
                     mmrl_status_string(expected), mmrl_last_error(instance));
        ++failures;
    }
    std::string title;
    if (result && mmrl_result_title(result)) title = mmrl_result_title(result);
    mmrl_result_free(result);
    return title;
}

void expect_title(mmrl_instance *instance, const std::string &path, const std::string &expected) {
    std::string title = discover(instance, path, MMRL_OK);
    if (title != expected) {
        std::fprintf(stderr, "%s: title\n  got      %s\n  expected %s\n", path.c_str(), title.c_str(), expected.c_str());
        ++failures;
    }
}

}  // namespace

int main() {
    if (!mmrl_has_builtin_transport()) {
        std::puts("no built-in transport in this build; skipping");
        return 77;
    }
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    socket_t listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == kBadSocket) return 1;
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof addr;
    if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 || listen(listener, 16) != 0 ||
        getsockname(listener, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
        std::fprintf(stderr, "cannot start the test server\n");
        return 1;
    }
    g_base = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port));
    std::thread server(serve, listener);

    mmrl_instance *instance = create("adapters/transport", 10000, 64 * 1024);
    if (instance) {
        expect_title(instance, "/t/hello", "200|" + g_base + "/hello|text/html|a, b|hello world");
        expect_title(instance, "/t/redirect", "200|" + g_base + "/hello|text/html|a, b|hello world");
        expect_title(instance, "/t/echo", "200|" + g_base + "/echo|text/plain|-|POST,yes,mmrl-test/1,ping");
        expect_title(instance, "/t/missing-page", "404|" + g_base + "/missing-page|text/plain|-|missing");
        discover(instance, "/t/missing", MMRL_ERR_FETCH);
        CHECK(std::strstr(mmrl_last_error(instance), "HTTP 404") != nullptr);
        discover(instance, "/t/redirect-file", MMRL_ERR_FETCH); /* Never follows a redirect off http(s). */
        discover(instance, "/t/loop", MMRL_ERR_FETCH);
        discover(instance, "/t/big", MMRL_ERR_LIMIT);
        mmrl_destroy(instance);
    }

    {
        Traffic traffic;
        instance = create("adapters/transport", 10000, 64 * 1024, &traffic);
        if (instance) {
            expect_title(instance, "/t/hello", "200|" + g_base + "/hello|text/html|a, b|hello world");
            CHECK(traffic.lines.size() >= 4);
            long send = find_line(traffic, 0, "send: b'GET /hello HTTP/1.1\\r\\n");
            CHECK(send == 0);
            if (send >= 0) {
                const std::string &line = traffic.lines[static_cast<std::size_t>(send)];
                std::printf("%s\n", line.c_str());
                CHECK(line.find("\\r\\nHost: 127.0.0.1:") != std::string::npos);
                CHECK(line.find("\\r\\nUser-Agent: mmrl-test/1\\r\\n") != std::string::npos);
                CHECK(ends_with(line, "\\r\\n\\r\\n'"));
            }
            long reply = find_line(traffic, 0, "reply: ");
            CHECK(reply > send);
            if (reply >= 0) CHECK(traffic.lines[static_cast<std::size_t>(reply)] == "reply: 'HTTP/1.1 200 OK\\r\\n'");
            long multi = find_line(traffic, 0, "header: X-Multi: a");
            CHECK(multi > reply);
            CHECK(find_line(traffic, 0, "header: X-Multi: b") > multi);
            CHECK(find_line(traffic, 0, "header: Content-Type: text/html; charset=utf-8") > reply);

            traffic.lines.clear();
            expect_title(instance, "/t/echo", "200|" + g_base + "/echo|text/plain|-|POST,yes,mmrl-test/1,ping");
            send = find_line(traffic, 0, "send: b'POST /echo HTTP/1.1\\r\\n");
            CHECK(send == 0);
            /* As http.client, the body goes out with the headers. */
            if (send >= 0) CHECK(ends_with(traffic.lines[static_cast<std::size_t>(send)], "\\r\\n\\r\\nping'"));

            traffic.lines.clear();
            expect_title(instance, "/t/redirect", "200|" + g_base + "/hello|text/html|a, b|hello world");
            /* Each request of a redirect chain is made, and shown, on its own. */
            long first = find_line(traffic, 0, "send: b'GET /redirect HTTP/1.1\\r\\n");
            CHECK(first == 0);
            CHECK(find_line(traffic, 0, "reply: 'HTTP/1.1 302 Found\\r\\n'") > first);
            CHECK(find_line(traffic, 0, "send: b'GET /hello HTTP/1.1\\r\\n") > first);
            CHECK(find_line(traffic, 0, "reply: 'HTTP/1.1 200 OK\\r\\n'") >= 0);
            mmrl_destroy(instance);
        }
    }

    /* --source-address, -4 and -6: the request leaves from that address, and only server addresses of its
       family are tried. WinHTTP cannot choose the address, so the instance is not made there. */
    for (const char *source : {"127.0.0.1", "0.0.0.0", "::", "192.0.2.1"}) {
        const std::string chosen = source;
        auto bind_to = [&](mmrl_config &config) { config.source_address = chosen.c_str(); };
#ifdef _WIN32
        instance = create("adapters/transport", 10000, 64 * 1024, nullptr, bind_to, MMRL_ERR_INVALID_ARGUMENT);
        CHECK(instance == nullptr);
        CHECK(std::strstr(mmrl_last_create_error(), "cannot connect from a chosen source address") != nullptr);
        mmrl_destroy(instance);
#else
        instance = create("adapters/transport", 10000, 64 * 1024, nullptr, bind_to);
        if (!instance) continue;
        if (chosen == "127.0.0.1" || chosen == "0.0.0.0") {
            expect_title(instance, "/t/peer", "200|" + g_base + "/peer|text/plain|-|127.0.0.1");
        } else {
            /* No IPv6 address for 127.0.0.1, and 192.0.2.1 (a documentation address) is not this machine's. */
            std::fprintf(stderr, "source address %s\n", source);
            discover(instance, "/t/peer", MMRL_ERR_FETCH);
            if (chosen == "::") {
                CHECK(std::strstr(mmrl_last_error(instance),
                                  "No remote IPv6 addresses available for connect. Can't use \"::\" as source address") != nullptr);
            }
        }
        mmrl_destroy(instance);
#endif
    }
    {
        /* Not checking certificates, and a client certificate, change nothing for plain http. */
        const std::string cert = std::string(MMRL_TEST_FIXTURES) + "/no-such-client.pem";
        instance = create("adapters/transport", 10000, 64 * 1024, nullptr, [&](mmrl_config &config) {
            config.no_check_certificate = 1;
            config.client_certificate = "";
            config.client_certificate_key = cert.c_str();
        });
        if (instance) {
            expect_title(instance, "/t/hello", "200|" + g_base + "/hello|text/html|a, b|hello world");
            mmrl_destroy(instance);
        }
    }

    /* Cookies: kept from every response of a redirect chain, sent again on each request, saved and loaded. */
    std::filesystem::create_directories(MMRL_TEST_OUTPUT);
    const std::string cookie_file = std::string(MMRL_TEST_OUTPUT) + "/transport-cookies.txt";
    instance = create("adapters/transport", 10000, 64 * 1024);
    if (instance) {
        expect_title(instance, "/t/set-cookie", "200|" + g_base + "/cookies/echo|text/plain|-|GET,b=2; a=1,,");
        expect_title(instance, "/t/cookies/echo", "200|" + g_base + "/cookies/echo|text/plain|-|GET,b=2; a=1,,");
        /* A request's own Cookie header wins over the jar. */
        expect_title(instance, "/t/cookies/own", "200|" + g_base + "/cookies/own|text/plain|-|GET,mine=1,,");
        /* 303 turns a POST into a GET without its body; 307 keeps both. */
        expect_title(instance, "/t/post-303", "200|" + g_base + "/cookies/echo|text/plain|-|GET,b=2; a=1,,");
        expect_title(instance, "/t/post-307", "200|" + g_base + "/cookies/echo|text/plain|-|POST,b=2; a=1,text/plain,ping");
        CHECK(mmrl_save_cookies(instance, cookie_file.c_str()) == MMRL_OK);
        mmrl_destroy(instance);
    }
    {
        std::ifstream in(cookie_file, std::ios::binary);
        std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
#ifdef _WIN32
        const std::string nl = "\r\n";
#else
        const std::string nl = "\n";
#endif
        const std::string expected = "# Netscape HTTP Cookie File" + nl + "# This file is generated by MMRL.  Do not edit." + nl + nl +
                                     "127.0.0.1\tFALSE\t/\tFALSE\t0\ta\t1" + nl +
                                     "127.0.0.1\tFALSE\t/cookies\tFALSE\t0\tb\t2" + nl;
        if (saved != expected) {
            std::fprintf(stderr, "saved cookies\n  got      %s\n  expected %s\n", saved.c_str(), expected.c_str());
            ++failures;
        }
    }
    instance = create("adapters/transport", 10000, 64 * 1024);
    if (instance) {
        const std::string missing = std::string(MMRL_TEST_OUTPUT) + "/no-such-cookies.txt";
        CHECK(mmrl_load_cookies(instance, missing.c_str(), nullptr, nullptr) == MMRL_OK);
        CHECK(mmrl_load_cookies(instance, cookie_file.c_str(), nullptr, nullptr) == MMRL_OK);
        expect_title(instance, "/t/cookies/echo", "200|" + g_base + "/cookies/echo|text/plain|-|GET,b=2; a=1,,");
        const std::string bad = std::string(MMRL_TEST_OUTPUT) + "/bad-cookies.txt";
        {
            std::ofstream out(bad, std::ios::binary);
            out << "not a cookie file\n";
        }
        CHECK(mmrl_load_cookies(instance, bad.c_str(), nullptr, nullptr) == MMRL_ERR_COOKIES);
        CHECK(std::string(mmrl_last_error(instance)) == "'" + bad + "' does not look like a Netscape format cookies file");
        mmrl_destroy(instance);
    }

    instance = create("adapters/transport", 1000, 0);
    if (instance) {
        auto start = std::chrono::steady_clock::now();
        discover(instance, "/t/slow", MMRL_ERR_FETCH);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        std::printf("timed-out request took %lld ms\n", static_cast<long long>(ms));
        CHECK(ms < 3500);
        mmrl_destroy(instance);
    }

    /* Generic discovery over the real transport. */
    instance = create("adapters/good", 10000, 0);
    if (instance) {
        mmrl_result *result = nullptr;
        std::string url = g_base + "/page.html";
        mmrl_status status = mmrl_discover(instance, url.c_str(), &result);
        CHECK(status == MMRL_OK);
        if (result) {
            CHECK(std::strcmp(mmrl_result_adapter(result), "generic") == 0);
            CHECK(mmrl_result_title(result) && std::strcmp(mmrl_result_title(result), "Loopback page") == 0);
            CHECK(mmrl_result_media_count(result) == 1);
            const mmrl_media *m = mmrl_result_media(result, 0);
            CHECK(m && (g_base + "/media/a.mp4") == m->url);
        } else {
            std::fprintf(stderr, "generic: %s\n", mmrl_last_error(instance));
        }
        mmrl_result_free(result);
        expect_title(instance, "/media/a.mp4", "a");
        mmrl_destroy(instance);
    }

    g_stop.store(true);
    socket_t wake = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (wake != kBadSocket) {
        connect(wake, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
        CLOSE_SOCKET(wake);
    }
    server.join();
    CLOSE_SOCKET(listener);
#ifdef _WIN32
    WSACleanup();
#endif
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("all transport tests passed");
    return 0;
}
