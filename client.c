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
#include <sys/ioctl.h>   // for ioctl(), TIOCGWINSZ, struct winsize
#include <termios.h>    // for raw mode safety (future-proof)

#define MAX_MESSAGES 500
#define MAX_INPUT 1024



static struct termios orig_termios;
static int raw_enabled = 0;

static void tui_restore_terminal(void) {
    if (raw_enabled) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
        raw_enabled = 0;
        write(STDOUT_FILENO, "\033[?25h", 6);
    }
}

static int tui_setup_terminal(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return -1;

    if (tcgetattr(STDIN_FILENO, &orig_termios) < 0)
        return -1;

    struct termios raw = orig_termios;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) < 0)
        return -1;

    raw_enabled = 1;
    write(STDOUT_FILENO, "\033[?25l", 6);
    atexit(tui_restore_terminal);
    return 0;
}

void tui_enable_raw() {
    tcgetattr(STDIN_FILENO, &orig_termios);

    struct termios raw = orig_termios;
    raw.c_lflag &= ~(ECHO | ICANON);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;

    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    write(STDOUT_FILENO, "\033[?25l", 6); // hide cursor
}

void tui_disable_raw() {
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
    write(STDOUT_FILENO, "\033[?25h", 6); // show cursor
}

typedef enum {
    LOGIN = 0,
    LOGOUT = 1,
    MESSAGE_SEND = 2,
    MESSAGE_RECV = 10,
    DISCONNECT = 12,
    SYSTEM = 13
} message_type_t;

// This is the message layout (1064 bytes total)
typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t timestamp;
    char username[32];
    char message[1024];
} message_t;

// This is for calling domain
static bool domain_specified = false;
static bool ip_specified = false;
static char domain_name[256];


// typedef enum MessageType { ... } message_type_t;
// typedef struct __attribute__((packed)) Message { ... } message_t;
typedef struct Settings {
    struct sockaddr_in server;
    bool quiet;
    int socket_fd;
    bool running;
    char username[32];
} settings_t;

static settings_t settings = {0};

static char* COLOR_RED = "\033[31m";
static char* COLOR_GRAY = "\033[90m";
static char* COLOR_RESET = "\033[0m";

void graceful_shutdown(int send_logout);
void tui_redraw(void);

int process_args(int argc, char *argv[]) {
    settings.server.sin_family = AF_INET;
    settings.server.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &settings.server.sin_addr);
    settings.quiet = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            printf("usage: ./client [--port PORT] [--ip IP] [--domain DOMAIN] [--quiet]\n");
            exit(0);
        }
        else if (strcmp(argv[i], "--quiet") == 0) {
            settings.quiet = true;
        }
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            settings.server.sin_port = htons(atoi(argv[++i]));
        }
        else if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) {
            ip_specified = true;
            if (inet_pton(AF_INET, argv[++i], &settings.server.sin_addr) != 1) {
                fprintf(stderr, "Error: invalid IP\n");
                return -1;
            }
        }
        else if (strcmp(argv[i], "--domain") == 0 && i + 1 < argc) {
            domain_specified = true;
            strcpy(domain_name, argv[++i]);
        }
	else if (strcmp(argv[i], "--tui") == 0) {
    		tui_enabled = true; // TUI
}
        else {
            fprintf(stderr, "Error: invalid argument %s\n", argv[i]);
            return -1;
        }
    }

    if (ip_specified && domain_specified) {
        fprintf(stderr, "Error: cannot specify both --ip and --domain\n");
        return -1;
    }

    if (domain_specified) {
        struct hostent *host = gethostbyname(domain_name);
        if (!host || host->h_addrtype != AF_INET) {
            fprintf(stderr, "Error: failed to resolve domain\n");
            return -1;
        }
        memcpy(&settings.server.sin_addr,
               host->h_addr_list[0],
               sizeof(struct in_addr));
    }

    return 0;
}

int get_username() {
    char *user = getenv("USER");
    if (user && strlen(user) > 0 && strlen(user) < 32) {
        strcpy(settings.username, user);
        return 0;
    }

    FILE *fp = popen("whoami", "r");
    if (!fp) return -1;

    if (!fgets(settings.username, sizeof(settings.username), fp)) {
        pclose(fp);
        return -1;
    }

    pclose(fp);
    settings.username[strcspn(settings.username, "\n")] = '\0';
    return 0;
}

void handle_signal(int sig) {
    (void)sig;
    settings.running = false;
}



ssize_t perform_full_read(void *buf, size_t n) { //Provides a safe read where it avoidds partial read 
    size_t total = 0;
    while (total < n) {
        ssize_t r = read(settings.socket_fd, (char*)buf + total, n - total);
        if (r <= 0) return r;
        total += r;
    }
    return total;
}

void* receive_messages_thread(void* arg) {
    // while some condition(s) are true
        // read message from the server (ensure no short reads)
        // check the message type
            // for message types, print the message and do highlight parsing (if not quiet)
            // for system types, print the message in gray with username SYSTEM
            // for disconnect types, print the reason in red with username DISCONNECT and exit
            // for anything else, print an error
	while (settings.running) {
        message_t msg;

        // Reads an entire message struct from the socket
        ssize_t r = perform_full_read(&msg, sizeof(msg));
        if (r <= 0) {
            settings.running = false;
            break;
        }

        // Convert fields from network order 
        msg.type = ntohl(msg.type);
        msg.timestamp = ntohl(msg.timestamp);

  
        if (msg.type == MESSAGE_RECV) {
            char timebuf[64];
            time_t t = msg.timestamp;

            // Format timestamp as YYYY-MM-DD HH:MM:SS
            strftime(timebuf, sizeof(timebuf),
                     "%Y-%m-%d %H:%M:%S",
                     localtime(&t));

            // Prepare the final printed message
            char final_msg[2048];
            strcpy(final_msg, msg.message);

            //If quiet mode is off thenn process mentions
	    if (!settings.quiet) {
		char mention[64];
     		snprintf(mention, sizeof(mention), "@%s", settings.username);

    		char temp[2048];
    		char *loc;

    		while ((loc = strstr(final_msg, mention)) != NULL) {
        		size_t prefix = loc - final_msg;

        		snprintf(temp, sizeof(temp),
                 		"%.*s\a%s%s%s%s",
                 		(int)prefix,
                 		final_msg,
                 		COLOR_RED,
                 		mention,
                 		COLOR_RESET,
                 		loc + strlen(mention));

        snprintf(final_msg, sizeof(final_msg), "%s", temp);
    }
}

            // Print formatted user message
            snprintf(tui_messages[tui_msg_count % MAX_MESSAGES],
         sizeof(tui_messages[0]),"[%s] %s: %s",timebuf, msg.username, final_msg);
		tui_msg_count++;
		pthread_mutex_lock(&tui_lock);

		/*if (tui_enabled) {
    			 // just signal redraw, DO NOT draw here
    // main TUI loop owns rendering
			} else {
    				printf("[%s] %s: %s\n", timebuf, msg.username, final_msg);
}*/
        }

else if (msg.type == SYSTEM) {
        snprintf(tui_messages[tui_msg_count % MAX_MESSAGES],
         sizeof(tui_messages[0]),
         "[SYSTEM] %s",
         msg.message);
	tui_msg_count++;
	pthread_mutex_lock(&tui_lock);
/*
if (tui_enabled) {
     // just signal redraw, DO NOT draw here
    // main TUI loop owns rendering
} else {
    printf("%s[SYSTEM] %s%s\n", COLOR_GRAY, msg.message, COLOR_RESET);
	fflush(stdout);
}*/
}


        // client must immediately stop sending when we disconnect
        else if (msg.type == DISCONNECT) {
            snprintf(tui_messages[tui_msg_count % MAX_MESSAGES],
         sizeof(tui_messages[0]),
         "[DISCONNECT] %s",
         msg.message);
tui_msg_count++;
pthread_mutex_lock(&tui_lock);
/*if (tui_enabled) {
     // just signal redraw, DO NOT draw here
    // main TUI loop owns rendering
	
} else {
    printf("%s[DISCONNECT] %s%s\n", COLOR_RED, msg.message, COLOR_RESET);
}*/
            fflush(stdout);
            settings.running = false;
            break;
        }
    }

    return NULL;
}

void cleanup() {
    if (settings.socket_fd >= 0) {
        close(settings.socket_fd);
        settings.socket_fd = -1;
    }
}

// Validates a message before sending it to the server
// Returns 0 if valid, -1 if invalid
int validate_message(const char *line) {
    size_t len = strlen(line);

    // Must be between 1 and 1023 characters
    if (len == 0 || len > 1023) {
        fprintf(stderr, "Error: invalid message length\n");
        return -1;
    }

    // Must contain only printable ASCII
    for (size_t i = 0; i < len; i++) {
        if (!isprint((unsigned char)line[i])) {
            fprintf(stderr, "Error: non-printable characters\n");
            return -1;
        }
    }

    return 0;
}

// Cleanly shuts down the client
// If send_logout is true, sends a LOGOUT message before closing
void graceful_shutdown(int send_logout) {
    if (send_logout && settings.socket_fd >= 0) {
        message_t logout = {0};
        logout.type = htonl(LOGOUT);
        write(settings.socket_fd, &logout, sizeof(logout));
    }

    if (settings.socket_fd >= 0) {
        close(settings.socket_fd);
        settings.socket_fd = -1;
    }

    settings.running = false;
}



// Clamp scroll value so it never goes out of bounds
void tui_clamp_scroll() {
    if (tui_scroll < 0)
        tui_scroll = 0;

    int max_scroll = tui_msg_count - 1;
    if (max_scroll < 0)
        max_scroll = 0;

    if (tui_scroll > max_scroll)
        tui_scroll = max_scroll;
}


void tui_redraw() {
    int rows = 24, cols = 80;
    struct winsize ws;

    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        rows = ws.ws_row;
        cols = ws.ws_col;
    }

    printf("\033[H\033[J"); // clear screen + home

    // Header
    printf("\033[7m mycord | ↑↓ scroll | Enter send | Ctrl+C quit \033[0m\n");

    int usable_lines = rows - 3; // header + input + buffer
    if (usable_lines < 1) usable_lines = 1;

    pthread_mutex_lock(&tui_lock);

    int end = tui_msg_count - tui_scroll;
    if (end < 0) end = 0;

    int start = end - usable_lines;
    if (start < 0) start = 0;

    for (int i = start; i < end; i++) {
        printf("%.*s\n", cols, tui_messages[i % MAX_MESSAGES]);
    }

    pthread_mutex_unlock(&tui_lock);

    // Input line at bottom
    printf("\033[%d;1H", rows);
    printf("> %.*s", cols - 2, tui_input);

    fflush(stdout);
}



int main(int argc, char *argv[]) {
    // setup sigactions (ill-advised to use signal for this project, use sigaction with default (0) flags instead)
    settings.running = true;

    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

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

    

    // create and send login message
	message_t login = {0};
	login.type = htonl(LOGIN);
    	strcpy(login.username, settings.username);
	write(settings.socket_fd, &login, sizeof(login));
    // create and start receive messages thread
    pthread_t recv_thread;
    if (pthread_create(&recv_thread, NULL, receive_messages_thread, NULL) != 0) {
        fprintf(stderr, "Error: failed to create receive thread\n");
        return 1;
    }
    // while some condition(s) are true
        // read a line from STDIN
        // do some error checking (handle EOF, EINTR, etc.)
        // send message to the server
    char *line = NULL;
    size_t len = 0;

   /* //Activates TUI mode
    if (tui_enabled) {
    tui_enable_raw();


    tui_input_len = 0;
    tui_input[0] = '\0';
    tui_scroll = 0;

    tui_redraw();  // initial draw

    while (settings.running) {
        char c;
        if (read(STDIN_FILENO, &c, 1) <= 0)
            break;

        if (c == '\n') {
            tui_input[tui_input_len] = '\0';

            if (validate_message(tui_input) == 0) {
                message_t msg = {0};
                msg.type = htonl(MESSAGE_SEND);
                strcpy(msg.message, tui_input);
                write(settings.socket_fd, &msg, sizeof(msg));
            }

            tui_input_len = 0;
            tui_input[0] = '\0';
        }
        else if (c == 27) { // arrow keys
            char seq[2];
            if (read(STDIN_FILENO, seq, 2) == 2) {
                if (seq[1] == 'A') tui_scroll++;
                if (seq[1] == 'B' && tui_scroll > 0) tui_scroll--;
            }
        }
        else if (tui_input_len < MAX_INPUT - 1 && isprint(c)) {
            tui_input[tui_input_len++] = c;
            tui_input[tui_input_len] = '\0';
        }

        tui_redraw();
    }

    tui_disable_raw();
    pthread_join(recv_thread, NULL);
    graceful_shutdown(1);
    return 0;
} */


    while (settings.running) {
        ssize_t n = getline(&line, &len, stdin);

        // Turns from  EOF to logout
        if (n <= 0) {
        graceful_shutdown(1);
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
        for (size_t i = 0; i < L; i++) {
            if (!isprint((unsigned char)line[i])) {
                printable = false;
		break;
	}
}

        // Remove trailing newline
	line[strcspn(line, "\n")] = '\0';

	// Validate message
	if (validate_message(line) != 0) {
    		break;  // Important for piped input (EOF)
}

        // Build MESSAGE_SEND
        message_t msg = {0};
        msg.type = htonl(MESSAGE_SEND);
        strcpy(msg.message, line);

        write(settings.socket_fd, &msg, sizeof(msg));
    }

    // wait for the thread / clean up
    pthread_join(recv_thread, NULL);
    // cleanup and return
    graceful_shutdown(0);
    return 0;
}
   
