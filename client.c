#include <stdbool.h>
#include <stdio.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <ctype.h>
#include <stdint.h>

// typedef enum MessageType { ... } message_type_t;
// typedef struct __attribute__((packed)) Message { ... } message_t;
typedef struct Settings {
    struct sockaddr_in server;
    bool quiet;
    int socket_fd;
    bool running;
    char username[32];
} settings_t;

static char* COLOR_RED = "\033[31m";
static char* COLOR_GRAY = "\033[90m";
static char* COLOR_RESET = "\033[0m";
static settings_t settings = {0};

int process_args(int argc, char *argv[]) {
    return -1;
}

int get_username() {
    return -1;
}

void handle_signal(int signal) {
    return;
}

ssize_t perform_full_read(void *buf, size_t n) {
    return -1;
}

void* receive_messages_thread(void* arg) {
    // while some condition(s) are true
        // read message from the server (ensure no short reads)
        // check the message type
            // for message types, print the message and do highlight parsing (if not quiet)
            // for system types, print the message in gray with username SYSTEM
            // for disconnect types, print the reason in red with username DISCONNECT and exit
            // for anything else, print an error
}

int main(int argc, char *argv[]) {
    // setup sigactions (ill-advised to use signal for this project, use sigaction with default (0) flags instead)
	setup_signal_handlers();
    // parse arguements
	if (process_args(argc, argv) < 0)
        	return 1;

    // get username
    	if (get_username() < 0)
        	return 1;

    // create socket
    	settings.socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    	if (settings.socket_fd < 0) {
        	fprintf(stderr, "Error: socket creation failed\n");
        	return 1;
    } 

    // connect to server
	 if (connect(settings.socket_fd, (struct sockaddr*)&settings.server,
                sizeof(settings.server)) < 0) {
        fprintf(stderr, "Error: connection failed: %s\n", strerror(errno));
        return 1;
    }

    settings.running = true;

    // create and send login message
	message_t login = {0};
	login.type = htonl(LOGIN);
    	strcpy(login.username, settings.username);

    write(settings.socket_fd, &login, sizeof(login));
    // create and start receive messages thread
	pthread_t recv_thread;
    	pthread_create(&recv_thread, NULL, receive_messages_thread, NULL);
    // while some condition(s) are true
        // read a line from STDIN
        // do some error checking (handle EOF, EINTR, etc.)
        // send message to the server
    char *line = NULL;
    size_t len = 0;

    while (settings.running) {
        ssize_t n = getline(&line, &len, stdin);

        // Turns from  EOF to logout
        if (n <= 0) {
            message_t logout = {0};
            logout.type = htonl(LOGOUT);
            write(settings.socket_fd, &logout, sizeof(logout));
            settings.running = false;
            break;
        }

      // Removes newline
        line[strcspn(line, "\n")] = 0;

        // Validate 1–1023 characters
        size_t L = strlen(line);
        if (L == 0 || L > 1023) {
            fprintf(stderr, "Error: invalid message length\n");
            continue;
        }

        // This is a printable ASCII check
        bool printable = true;
        for (size_t i = 0; i < L; i++)
            if (!isprint(line[i]))
                printable = false;

        if (!printable) {
            fprintf(stderr, "Error: non-printable characters\n");
            continue;
        }

        // Build MESSAGE_SEND
        message_t msg = {0};
        msg.type = htonl(MESSAGE_SEND);
        strcpy(msg.message, line);

        write(settings.socket_fd, &msg, sizeof(msg));
    }

    // wait for the thread / clean up

    // cleanup and return
}
