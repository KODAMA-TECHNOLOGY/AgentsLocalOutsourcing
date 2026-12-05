// Delayed model stand-in used by performance_regression.py; no model/GPU needed.
#include <winsock2.h>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
int main(int argc, char** argv) {
    int port = 0;
    for (int i = 1; i + 1 < argc; ++i)
        if (!strcmp(argv[i], "--port")) port = atoi(argv[i + 1]);
    printf("stub starting\n"); fflush(stdout);
    Sleep(3000);
    WSADATA data{}; WSAStartup(MAKEWORD(2, 2), &data);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{}; address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(port);
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address))) return 2;
    listen(listener, SOMAXCONN);
    printf("stub ready\n"); fflush(stdout);
    while (true) { SOCKET client = accept(listener, nullptr, nullptr); if (client != INVALID_SOCKET) closesocket(client); }
}
