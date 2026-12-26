// Asks nexHEN's daemon to reload ShellUI, exactly as its Debug > Reload ShellUI button does.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
int main(void) {
    const char request[9] = {0}; // command ACTION=0, then ARG_INT=0 ACTION_RESTART_SHELLUI=0
    unsigned status = 0; // the answer starts with it: 4 bytes, 0 is accepted
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(9030)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval wait = {.tv_sec = 10};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (connect(fd, (struct sockaddr *)&to, sizeof to) || send(fd, request, sizeof request, 0) != sizeof request) {
        perror("nexHEN daemon");
        return 1;
    }
    shutdown(fd, SHUT_WR);
    const int whole = recv(fd, &status, sizeof status, MSG_WAITALL) == sizeof status;
    if (whole)
        printf("reload: status %u\n", ntohl(status));
    else
        printf("reload: no whole answer\n");
    close(fd);
    return whole && status == 0 ? 0 : 1; // no answer, or a refusal, is not a reload
}
