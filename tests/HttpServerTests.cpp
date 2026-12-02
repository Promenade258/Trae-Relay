#include "common/HttpServer.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <iostream>
#include <string>

#pragma comment(lib, "ws2_32.lib")

namespace {

int failures = 0;

void check(bool condition, const char* name) {
    if (condition) return;
    std::cerr << "FAIL: " << name << '\n';
    ++failures;
}

bool sendAll(SOCKET socket, const std::string& data) {
    size_t offset = 0;
    while (offset < data.size()) {
        const int sent = ::send(socket, data.data() + offset,
                                static_cast<int>(data.size() - offset), 0);
        if (sent == SOCKET_ERROR) return false;
        offset += static_cast<size_t>(sent);
    }
    return true;
}

std::string exchange(int port, const std::string& request) {
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET) return {};
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        !sendAll(socket, request)) {
        closesocket(socket);
        return {};
    }

    std::string response;
    char buffer[4096];
    for (;;) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(socket, &readSet);
        timeval timeout{ 2, 0 };
        if (::select(0, &readSet, nullptr, nullptr, &timeout) <= 0) break;
        const int received = ::recv(socket, buffer, sizeof(buffer), 0);
        if (received <= 0) break;
        response.append(buffer, static_cast<size_t>(received));
    }
    closesocket(socket);
    return response;
}

} // namespace

int main() {
    WSADATA data{};
    check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "WSAStartup");

    HttpServer server;
    std::atomic<bool> handlerCalled{ false };
    server.authorizer = [](const HttpRequest& request) {
        return request.path == "/health" || request.header("x-test-auth") != nullptr;
    };
    server.handler = [&](const HttpRequest& request, HttpResponseWriter& response) {
        handlerCalled = true;
        response.respond(200, "text/plain", request.body, { { "Connection", "close" } });
    };
    std::string error;
    check(server.start("127.0.0.1", 0, error), "start loopback server");

    const int port = server.port();
    const std::string unauthorized = exchange(port,
        "POST /v1/chat/completions HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Length: 1000000\r\n\r\n");
    check(unauthorized.rfind("HTTP/1.1 401", 0) == 0, "reject before reading body");
    check(!handlerCalled.load(), "unauthorized request does not enter handler");

    const std::string oversizedHealth = exchange(port,
        "GET /health HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Length: 9000\r\n\r\n");
    check(oversizedHealth.rfind("HTTP/1.1 413", 0) == 0, "limit GET request body");

    const std::string accepted = exchange(port,
        "POST /v1/chat/completions HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "X-Test-Auth: 1\r\n"
        "Content-Length: 4\r\n"
        "Connection: close\r\n\r\n"
        "test");
    check(accepted.rfind("HTTP/1.1 200", 0) == 0, "accept authorized request");
    check(accepted.ends_with("test"), "read authorized request body");

    server.stop();
    WSACleanup();
    if (failures == 0) std::cout << "HttpServerTests: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
