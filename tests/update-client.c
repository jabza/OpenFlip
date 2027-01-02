/* Drive the updater through the shell's own client. Prints one status line. */
#include "client.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    static const char *const names[] = {"GetStatus", "Check", "Install", "Restart", "Automatic", "Manual"};
    static const char *const states[] = {"idle", "checking", "available", "downloading", "installing", "ready",
                                         "trial", "rolled-back"};
    struct update_snapshot s = {0};
    struct update_client *client = update_client_open();
    for (unsigned i = 0; argc == 2 && i < sizeof names / sizeof *names; ++i) {
        if (strcmp(argv[1], names[i])) continue;
        if (!update_client_send(client, (enum update_request)i)) return 1;
        for (int tries = 0; !s.known && tries < 300; ++tries) {
            struct pollfd peer;
            int timeout = update_client_poll(client, &peer, 100);
            if (poll(&peer, 1, timeout) < 0) return 1;
            update_client_update(client, &s);
        }
        char label[UPDATE_LABEL];
        update_label(&s, label);
        printf("UPDATE|%s|%s|%s|%d|%s|%d|%s|%s\n", s.known ? states[s.state] : "unknown", s.current, s.available,
               s.progress, s.problem, s.automatic, label, names[update_action(&s)]);
        update_client_close(client);
        return !s.known;
    }
    return 2;
}
