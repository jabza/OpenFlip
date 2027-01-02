// Telegram's own library, in a process of its own: a line in is a question, a line
// out is an answer or news, both in JSON. So it can end when nobody needs it, and
// takes its memory with it. The service for Messages starts it and knows what to say.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <td/telegram/td_json_client.h>

static void *ask(void *client)
{
    char *line = NULL;
    size_t room = 0;
    while (getline(&line, &room, stdin) > 0) td_send(*(int *)client, line);
    // The service is gone. What it still has to write, it wrote when it was told to close.
    _Exit(0);
}

int main(void)
{
    // Its journal would tell who writes to whom.
    td_execute("{\"@type\":\"setLogVerbosityLevel\",\"new_verbosity_level\":0}");
    static int client;
    client = td_create_client_id();
    td_send(client, "{\"@type\":\"getOption\",\"name\":\"version\"}"); // It wakes up with the first question.
    pthread_t asks;
    if (pthread_create(&asks, NULL, ask, &client)) return 1;
    for (;;) {
        const char *said = td_receive(600);
        if (said && (puts(said) < 0 || fflush(stdout))) return 0;
    }
}
