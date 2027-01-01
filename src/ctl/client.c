#include "client.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "eco/control.h"
#include "eco/util.h"

/* Returns a connected socket, or -1 with errno set. */
static int connect_daemon(void)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	char dir[ECO_PATH_MAX];
	int fd, err;

	if (eco_runtime_dir(dir, sizeof(dir)) < 0 ||
	    eco_path(addr.sun_path, sizeof(addr.sun_path), dir, ECO_CONTROL_SOCKET) < 0)
		return -1;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
		return fd;
	err = errno;
	close(fd);
	errno = err;
	return -1;
}

/* Runs in the child. Uses the ecod next to this program, so that a build
 * directory and an installed copy do not mix; otherwise the one in PATH. */
static _Noreturn void exec_daemon(const char *log)
{
	char path[ECO_PATH_MAX];
	ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
	int in = open("/dev/null", O_RDONLY);
	int out = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0600);
	char *slash;

	/* Its own session: closing the terminal must not stop it. */
	if (in < 0 || out < 0 || setsid() < 0 || chdir("/") < 0 || dup2(in, STDIN_FILENO) < 0 ||
	    dup2(out, STDOUT_FILENO) < 0 || dup2(out, STDERR_FILENO) < 0)
		_exit(127);
	if (in > STDERR_FILENO)
		close(in);
	if (out > STDERR_FILENO)
		close(out);
	signal(SIGTSTP, SIG_DFL); /* the menus ignore it */
	if (len > 0) {
		path[len] = '\0';
		slash = strrchr(path, '/');
		if (slash && (size_t)(slash - path) + sizeof("/ecod") <= sizeof(path)) {
			strcpy(slash, "/ecod");
			execl(path, "ecod", (char *)NULL);
		}
	}
	execlp("ecod", "ecod", (char *)NULL);
	dprintf(STDERR_FILENO, "cannot run ecod: %s\n", strerror(errno));
	_exit(127);
}

/* Explains a failed start with the last line that ecod logged. */
static void explain_failure(const char *log, char reply[REPLY_SIZE])
{
	char text[4096];
	const char *last;
	ssize_t len = eco_read_file(log, text, sizeof(text));

	while (len > 0 && text[len - 1] == '\n')
		text[--len] = '\0';
	if (len <= 0) {
		strcpy(reply, "ecod did not start");
		return;
	}
	last = strrchr(text, '\n');
	last = last ? last + 1 : text;
	if (strncmp(last, "ecod: error: ", 13) == 0)
		last += 13;
	snprintf(reply, REPLY_SIZE, "ecod did not start: %s", last);
}

int ensure_daemon(char reply[REPLY_SIZE])
{
	const struct timespec wait = { .tv_nsec = 50 * 1000 * 1000 };
	char dir[ECO_PATH_MAX], log[ECO_PATH_MAX];
	int fd = connect_daemon();
	int grace = 10; /* another ecoctl may have started one at the same time */
	pid_t pid;

	if (fd >= 0) {
		close(fd);
		return 0;
	}
	/* Anything else, such as a missing runtime directory, would stop ecod too. */
	if ((errno != ENOENT && errno != ECONNREFUSED) ||
	    eco_runtime_dir(dir, sizeof(dir)) < 0 ||
	    eco_path(log, sizeof(log), dir, "ecod.log") < 0) {
		snprintf(reply, REPLY_SIZE, "cannot reach ecod (%s)", strerror(errno));
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		snprintf(reply, REPLY_SIZE, "cannot start ecod (%s)", strerror(errno));
		return -1;
	}
	if (pid == 0)
		exec_daemon(log);

	for (int i = 0; i < 100 && grace > 0; i++) { /* five seconds */
		nanosleep(&wait, NULL);
		fd = connect_daemon();
		if (fd >= 0) {
			close(fd);
			return 1;
		}
		if (pid == 0 || waitpid(pid, NULL, WNOHANG) == pid) {
			pid = 0;
			grace--;
		}
	}
	explain_failure(log, reply);
	return -1;
}

int request(const char *command, const char *arg, char reply[REPLY_SIZE])
{
	const struct timeval limit = { .tv_sec = 3 }; /* never hang the menus */
	char line[512];
	size_t len = 0;
	int n = snprintf(line, sizeof(line), "%s%s%s\n", command, arg ? " " : "", arg ? arg : "");
	int fd;

	if (n < 0 || (size_t)n >= sizeof(line) || strchr(line, '\n') != line + n - 1) {
		strcpy(reply, "invalid argument");
		return -1;
	}
	fd = connect_daemon();
	if (fd < 0) {
		snprintf(reply, REPLY_SIZE, "cannot reach ecod (%s)", strerror(errno));
		return -1;
	}
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
	if (send(fd, line, (size_t)n, MSG_NOSIGNAL) == n) {
		ssize_t got;

		while (len < REPLY_SIZE - 1 &&
		       (got = read(fd, reply + len, REPLY_SIZE - 1 - len)) > 0)
			len += (size_t)got;
	}
	close(fd);
	reply[len] = '\0';
	if (len >= 3 && memcmp(reply, "ok\n", 3) == 0) {
		memmove(reply, reply + 3, len - 2);
		return 0;
	}
	if (len == 0)
		strcpy(reply, "no reply from ecod");
	else if (strncmp(reply, "error: ", 7) == 0)
		memmove(reply, reply + 7, len - 6);
	reply[strcspn(reply, "\n")] = '\0';
	return -1;
}
