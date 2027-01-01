// loginwindow: who is at the screen, and everything that only root may do for
// them. Run by launchd as root, with the program of the desktop:
//
//   loginwindow <program> [<argument>...]
//
// With --login that program is the window in which a person logs in; it runs as
// _windowserver and can do nothing else. After the right password it runs as
// that person, until they log out. Passwords are checked by PAM (the service
// "loginwindow"), people are those of Directory Services.
//
// Each of the two has one end of a socket (NEXIT_LOGIN_FD) and writes lines of
// words in percent-encoding, "<number> <verb> [<word>...]". The answer is
// "<number> ok [<word>...]" or "<number> error <what to show>".
//
//   the login window:  accounts, login <user> <password>,
//                      create <user> <full name> <password>
//   the desktop:       locked, unlock <password>
//   both:              ready, sleep
//
// They end with 90 to restart the computer and with 91 to turn it off.
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <fcntl.h>
#include <grp.h>
#include <login_cap.h>
#include <poll.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <syslog.h>
#include <unistd.h>

#include <IOKit/pwr_mgt/IOPMLib.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Words = std::vector<std::string>;

constexpr const char *window_user = "_windowserver";
constexpr const char *screen = "/var/run/windowserver/wayland-0"; // nexit-session makes it
constexpr const char *last_file = "/var/db/loginwindow.last";
// One line with a user who is logged in without a password when the computer
// starts. Only root can write it, and only once per start is it followed.
constexpr const char *auto_file = "/Local/Library/Preferences/org.nexit.loginwindow.autologin";
constexpr const char *auto_used = "/var/run/loginwindow.autologin";
constexpr int restart_status = 90, shutdown_status = 91;
constexpr std::size_t longest_line = 8192;

int wake_pipe[2];
volatile std::sig_atomic_t stopping = 0;

// MARK: words

std::string encoded(std::string_view text) {
	static constexpr char hex[] = "0123456789ABCDEF";
	std::string out;
	for (const unsigned char c : text) {
		if (std::isalnum(c) && c < 128) out += char(c);
		else (out += '%') += {hex[c >> 4], hex[c & 15]};
	}
	return out;
}

std::string decoded(std::string_view text) {
	const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
	std::string out;
	for (std::size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
			out += char(digit(text[i + 1]) * 16 + digit(text[i + 2]));
			i += 2;
		} else {
			out += text[i];
		}
	}
	return out;
}

Words words_of(std::string_view line) {
	Words out;
	while (true) {
		const auto end = line.find(' ');
		out.push_back(decoded(line.substr(0, end)));
		if (end == line.npos) return out;
		line.remove_prefix(end + 1);
	}
}

void forget(std::string &secret) { explicit_bzero(secret.data(), secret.size()); }

// MARK: people

struct Person {
	std::string name, real, home, shell;
	uid_t uid = 0;
	gid_t gid = 0;
	bool has_password = false; // one that can be typed, or none is needed
};

Person person_of(const passwd &p) {
	std::string real = p.pw_gecos ? p.pw_gecos : "";
	real.resize(std::min(real.size(), real.find(',')));
	return {.name = p.pw_name, .real = real.empty() ? p.pw_name : real, .home = p.pw_dir, .shell = p.pw_shell,
		.uid = p.pw_uid, .gid = p.pw_gid, .has_password = p.pw_passwd && p.pw_passwd[0] != '*'};
}

// Not the accounts of services, which have no shell.
bool is_person(const passwd &p) {
	const std::string_view shell = p.pw_shell ? p.pw_shell : "";
	return p.pw_uid >= 1000 && p.pw_uid < 60000 && !shell.ends_with("/nologin") && !shell.ends_with("/false");
}

std::optional<Person> find_person(const std::string &name) {
	const passwd *p = getpwnam(name.c_str());
	return p && is_person(*p) ? std::optional(person_of(*p)) : std::nullopt;
}

// Who can log in, by full name.
std::vector<Person> people() {
	std::vector<Person> out;
	setpwent();
	while (const passwd *p = getpwent())
		if (is_person(*p) && std::ranges::find(out, p->pw_name, &Person::name) == out.end()) out.push_back(person_of(*p));
	endpwent();
	std::erase_if(out, [](const Person &p) { return !p.has_password; });
	std::ranges::sort(out, [](const Person &a, const Person &b) { return strcasecmp(a.real.c_str(), b.real.c_str()) < 0; });
	return out;
}

std::string first_line(const char *file) {
	std::ifstream in(file);
	std::string line;
	std::getline(in, line);
	return line;
}

// MARK: programs

// Its exit status; `input` is what it reads.
int run(const std::vector<const char *> &command, const std::string &input = {}) {
	int in[2];
	if (pipe2(in, O_CLOEXEC) != 0) return -1;
	const pid_t pid = fork();
	if (pid == 0) {
		dup2(in[0], STDIN_FILENO);
		auto argv = command;
		argv.push_back(nullptr);
		signal(SIGPIPE, SIG_DFL);
		execv(argv[0], const_cast<char *const *>(argv.data()));
		_exit(127);
	}
	close(in[0]);
	if (pid > 0 && !input.empty() && write(in[1], input.data(), input.size()) < 0) syslog(LOG_ERR, "%s: %m", command[0]);
	close(in[1]);
	int status = -1;
	while (pid > 0 && waitpid(pid, &status, 0) < 0)
		if (errno != EINTR) return -1;
	return pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// MARK: passwords

int converse(int count, const pam_message **messages, pam_response **answers, void *password) {
	auto *out = static_cast<pam_response *>(calloc(std::size_t(count), sizeof(pam_response)));
	if (!out) return PAM_BUF_ERR;
	for (int i = 0; i < count; ++i) {
		const int style = messages[i]->msg_style;
		if (style == PAM_PROMPT_ECHO_OFF && password) out[i].resp = strdup(static_cast<const char *>(password));
		else if (style == PAM_PROMPT_ECHO_ON || style == PAM_PROMPT_ECHO_OFF) {
			for (int k = 0; k < i; ++k) free(out[k].resp);
			free(out);
			return PAM_CONV_ERR;
		}
	}
	*answers = out;
	return PAM_SUCCESS;
}

// What to show when it is not right.
std::optional<std::string> refused(const Person &who, std::string &password) {
	const pam_conv conversation{converse, password.data()};
	pam_handle_t *pam = nullptr;
	int error = pam_start("loginwindow", who.name.c_str(), &conversation, &pam);
	if (error == PAM_SUCCESS) error = pam_set_item(pam, PAM_TTY, "ttyv0");
	bool known = false;
	if (error == PAM_SUCCESS) error = pam_authenticate(pam, PAM_SILENT);
	if (error == PAM_SUCCESS) {
		known = true;
		error = pam_acct_mgmt(pam, PAM_SILENT);
	}
	pam_end(pam, error);
	if (error == PAM_SUCCESS) return std::nullopt;
	syslog(LOG_AUTH | LOG_NOTICE, "%s was not let in: %s", who.name.c_str(), pam_strerror(nullptr, error));
	// Guessing takes time.
	sleep(1);
	return known ? "This account cannot be used now." : "The password is wrong.";
}

// MARK: the two programs

struct Child {
	pid_t pid = 0;
	int fd = -1;
	std::string buffer;
	time_t since = 0;
	explicit operator bool() const { return pid > 0; }
};

class LoginWindow {
public:
	explicit LoginWindow(std::vector<char *> command) : command_(std::move(command)) {}
	void run_forever();

private:
	void wait_for_screen() const;
	void show_window();
	void start_desktop();
	[[noreturn]] void become(const Person &who, int fd, Words environment, bool window) const;
	[[noreturn]] void lead(const Person &who, int fd, const Words &environment) const;
	void spawn(Child &child, const Person &who, Words environment, bool window);
	void read(Child &child);
	std::string answer(Child &from, Words &words);
	std::string log_in(Words &words);
	std::string create(Words &words);
	void ended(Child &child, int status);
	void stop(Child &child) const;
	[[noreturn]] void power(bool restart) const;

	std::vector<char *> command_;
	Child window_, desktop_;
	std::optional<Person> person_;
	bool locked_ = false;
	int crashes_ = 0;
};

bool can_sleep() {
	char states[64] = {};
	std::size_t size = sizeof states - 1;
	return sysctlbyname("hw.acpi.supported_sleep_state", states, &size, nullptr, 0) == 0 && std::strstr(states, "S3");
}

// A socket file alone may be left from a compositor that has gone.
void LoginWindow::wait_for_screen() const {
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, screen, sizeof address.sun_path);
	while (!stopping) {
		const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		const bool there = connect(fd, reinterpret_cast<sockaddr *>(&address), SUN_LEN(&address)) == 0;
		close(fd);
		if (there) return;
		usleep(200'000);
	}
}

// As this user, with nothing of ours but the socket.
void LoginWindow::become(const Person &who, int fd, Words environment, bool window) const {
	if (dup2(fd, 3) < 0) _exit(126);
	closefrom(4);
	const passwd *p = getpwnam(who.name.c_str());
	// The graphics card is for the group video.
	const group *video = getgrnam("video");
	const bool card = access("/dev/dri/card0", F_OK) == 0;
	const gid_t video_id = video ? video->gr_gid : gid_t(-1);
	if (!p || p->pw_uid != who.uid || setusercontext(nullptr, const_cast<passwd *>(p), who.uid, LOGIN_SETGROUP | LOGIN_SETLOGIN | LOGIN_SETPRIORITY | LOGIN_SETRESOURCES | LOGIN_SETUMASK) != 0) _exit(126);
	if (card && video_id != gid_t(-1)) {
		std::vector<gid_t> groups(NGROUPS_MAX + 2);
		const int count = getgroups(int(groups.size()) - 1, groups.data());
		if (count < 0) _exit(126);
		groups.resize(std::size_t(count));
		if (std::ranges::find(groups, video_id) == groups.end()) groups.push_back(video_id);
		if (setgroups(int(groups.size()), groups.data()) != 0) _exit(126);
	}
	if (setuid(who.uid) != 0 || setuid(0) == 0) _exit(126);
	if (chdir(window ? "/" : who.home.c_str()) != 0 && chdir("/") != 0) _exit(126);

	const auto put = [&](const char *name, const std::string &value) { environment.push_back(std::string(name) + '=' + value); };
	put("HOME", window ? "/var/run/windowserver/login" : who.home);
	put("USER", who.name);
	put("LOGNAME", who.name);
	put("SHELL", who.shell);
	put("LANG", "C.UTF-8");
	put("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin");
	put("XDG_SESSION_TYPE", "wayland");
	put("WAYLAND_DISPLAY", screen);
	put("NEXIT_LOGIN_FD", "3");
	if (can_sleep()) put("NEXIT_CAN_SLEEP", "1");
	// Without a graphics driver Mesa draws on the processor.
	if (!card) put("LIBGL_ALWAYS_SOFTWARE", "1");
	std::vector<char *> env;
	for (auto &e : environment) env.push_back(e.data());
	env.push_back(nullptr);
	auto argv = command_;
	char login[] = "--login";
	if (window) argv.push_back(login);
	argv.push_back(nullptr);
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, nullptr);
	for (const int s : {SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGPIPE}) signal(s, SIG_DFL);
	execve(argv[0], argv.data(), env.data());
	_exit(127);
}

pid_t led = 0;

// Holds the session of PAM open while the desktop runs, and ends like it.
void LoginWindow::lead(const Person &who, int fd, const Words &environment) const {
	const pam_conv conversation{converse, nullptr};
	pam_handle_t *pam = nullptr;
	int error = pam_start("loginwindow", who.name.c_str(), &conversation, &pam);
	if (error == PAM_SUCCESS) error = pam_set_item(pam, PAM_TTY, "ttyv0");
	if (error == PAM_SUCCESS) error = pam_setcred(pam, PAM_ESTABLISH_CRED);
	if (error == PAM_SUCCESS) error = pam_open_session(pam, 0);
	if (error != PAM_SUCCESS) syslog(LOG_ERR, "no session for %s: %s", who.name.c_str(), pam_strerror(pam, error));

	// The signal may come before there is anybody to pass it on to.
	sigset_t term, before;
	sigemptyset(&term);
	sigaddset(&term, SIGTERM);
	sigprocmask(SIG_BLOCK, &term, &before);
	signal(SIGTERM, [](int) { if (led > 0) kill(led, SIGTERM); });
	for (const int s : {SIGCHLD, SIGINT, SIGHUP}) signal(s, SIG_DFL);
	led = fork();
	if (led == 0) {
		setsid();
		become(who, fd, environment, false);
	}
	close(fd);
	sigprocmask(SIG_SETMASK, &before, nullptr);
	int status = 0;
	while (led > 0 && waitpid(led, &status, 0) < 0)
		if (errno != EINTR) break;
	// What it started and did not take along.
	if (led > 0) kill(-led, SIGHUP);
	pam_close_session(pam, 0);
	pam_setcred(pam, PAM_DELETE_CRED);
	pam_end(pam, error);
	_exit(led > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}

void LoginWindow::spawn(Child &child, const Person &who, Words environment, bool window) {
	// It is started again after an accident, but not in a mad rush.
	if (child.since && time(nullptr) - child.since < 2) sleep(1);
	wait_for_screen();
	if (stopping) return;
	// The screen is for this one. Who is connected stays.
	if (chown(screen, who.uid, gid_t(-1)) != 0 || chmod(screen, 0600) != 0) syslog(LOG_ERR, "%s: %m", screen);
	const std::string runtime = window ? "/var/run/windowserver/login" : "/var/run/user/" + std::to_string(who.uid);
	mkdir("/var/run/user", 0755);
	mkdir(runtime.c_str(), 0700);
	if (lchown(runtime.c_str(), who.uid, who.gid) != 0 || chmod(runtime.c_str(), 0700) != 0) syslog(LOG_ERR, "%s: %m", runtime.c_str());
	environment.push_back("XDG_RUNTIME_DIR=" + runtime);

	int ends[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
		syslog(LOG_ERR, "socketpair: %m");
		return;
	}
	const pid_t pid = fork();
	if (pid == 0) {
		close(ends[0]);
		if (!window) lead(who, ends[1], environment);
		setsid();
		become(who, ends[1], environment, true);
	}
	close(ends[1]);
	fcntl(ends[0], F_SETFL, O_NONBLOCK);
	child = {.pid = pid, .fd = ends[0], .buffer = {}, .since = time(nullptr)};
	if (pid < 0) syslog(LOG_ERR, "fork: %m");
}

void LoginWindow::show_window() {
	const passwd *p = getpwnam(window_user);
	if (!p) {
		syslog(LOG_ERR, "there is no user %s", window_user);
		std::exit(1);
	}
	spawn(window_, person_of(*p), {}, true);
}

void LoginWindow::start_desktop() {
	// Disks that are plugged in belong to who sits at the screen.
	run({"/usr/libexec/consoleuser", "set", person_->name.c_str()});
	Words environment{"NEXIT_SESSION_LEAVES=1"};
	if (locked_) environment.push_back("NEXIT_LOCKED=1");
	// Who has no password could not come back.
	environment.push_back(std::string("NEXIT_CAN_LOCK=") + (person_->has_password ? "1" : "0"));
	spawn(desktop_, *person_, environment, false);
}

void LoginWindow::stop(Child &child) const {
	if (child) kill(child.pid, SIGTERM);
}

void LoginWindow::power(bool restart) const {
	run({"/sbin/shutdown", restart ? "-r" : "-h", "now"});
	// launchd ends us before the system is down.
	sleep(120);
	std::exit(1);
}

// MARK: what they ask for

void LoginWindow::read(Child &child) {
	char part[4096];
	const ssize_t n = ::read(child.fd, part, sizeof part);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (n <= 0 || child.buffer.size() + std::size_t(n) > longest_line) {
		// Nothing more to say, or nonsense. It ends by itself.
		close(std::exchange(child.fd, -1));
		forget(child.buffer);
		child.buffer.clear();
		return;
	}
	child.buffer.append(part, std::size_t(n));
	explicit_bzero(part, sizeof part);
	for (std::size_t end; child.fd >= 0 && (end = child.buffer.find('\n')) != std::string::npos;) {
		auto words = words_of(std::string_view(child.buffer).substr(0, end));
		std::fill_n(child.buffer.begin(), end, ' ');
		child.buffer.erase(0, end + 1);
		if (words.size() < 2) continue;
		const std::string line = words[0].substr(0, 12) + ' ' + answer(child, words) + '\n';
		for (auto &w : words) forget(w);
		if (child.fd >= 0 && send(child.fd, line.data(), line.size(), MSG_NOSIGNAL) < 0) syslog(LOG_ERR, "answer: %m");
	}
}

std::string error(std::string_view why) { return "error " + encoded(why); }

std::string LoginWindow::answer(Child &from, Words &words) {
	const std::string verb = words[1];
	if (verb == "sleep") {
		const io_connect_t power = IOPMFindPowerManagement(MACH_PORT_NULL);
		return power && IOPMSleepSystem(power) == kIOReturnSuccess ? "ok" : error("The computer can’t sleep.");
	}
	if (&from == &window_) {
		if (verb == "ready") return "ok";
		// Somebody has logged in; the window only waits for the desktop.
		if (person_) return error("Somebody is logged in already.");
		if (verb == "accounts") {
			std::string out = "ok " + encoded(first_line(last_file));
			for (const auto &p : people()) out += ' ' + encoded(p.name) + ' ' + encoded(p.real);
			return out;
		}
		if (verb == "login" && words.size() == 4) return log_in(words);
		if (verb == "create" && words.size() == 5) return create(words);
	} else {
		if (verb == "ready") {
			stop(window_);
			return "ok";
		}
		if (verb == "locked") {
			locked_ = person_->has_password;
			return "ok";
		}
		if (verb == "unlock" && words.size() == 3) {
			if (const auto why = refused(*person_, words[2])) return error(*why);
			locked_ = false;
			return "ok";
		}
	}
	return error("That cannot be done.");
}

std::string LoginWindow::log_in(Words &words) {
	const auto who = find_person(words[2]);
	if (!who) return error("There is no such account.");
	if (const auto why = refused(*who, words[3])) return error(*why);
	person_ = who;
	locked_ = false;
	crashes_ = 0;
	std::ofstream(last_file) << who->name << '\n';
	run({"/usr/sbin/createhomedir", "-u", who->name.c_str()});
	return "ok"; // the desktop is started after the answer
}

// The first person of a new computer, and only the first.
std::string LoginWindow::create(Words &words) {
	const std::string &name = words[2], &real = words[3];
	if (!people().empty()) return error("This computer has accounts already.");
	const auto letter = [](char c) { return c >= 'a' && c <= 'z'; };
	if (name.empty() || name.size() > 32 || !letter(name[0]) ||
		!std::ranges::all_of(name, [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '_'; }))
		return error("This account name cannot be used.");
	if (getpwnam(name.c_str()) || getgrnam(name.c_str())) return error("There is an account or a group with that name.");
	if (real.empty() || real.size() > 200 || std::ranges::any_of(real, [](unsigned char c) { return c < 32 || c == ':' || c == 127; }))
		return error("This full name cannot be used.");
	if (words[4].empty() || words[4].size() > 128) return error("This password cannot be used.");

	static constexpr char letters[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	std::string salt = "$6$";
	for (int i = 0; i < 16; ++i) salt += letters[arc4random_uniform(64)];
	const char *hash = crypt(words[4].c_str(), salt.c_str());
	if (!hash || hash[0] != '$') return error("The account could not be made.");
	// A line on its input: the hash is not for everybody who looks at ps.
	if (const int status = run({"/usr/sbin/adduser", "-q", "--admin", "-f", "-"}, name + ":::" + real + ":/bin/zsh:" + hash + '\n'); status != 0) {
		syslog(LOG_ERR, "adduser for %s ended with %d", name.c_str(), status);
		return error("The account could not be made.");
	}
	syslog(LOG_AUTH | LOG_NOTICE, "the first account is %s", name.c_str());
	return "ok";
}

// MARK: coming and going

void LoginWindow::ended(Child &child, int status) {
	const bool window = &child == &window_;
	const time_t lived = time(nullptr) - child.since;
	if (child.fd >= 0) close(child.fd);
	child = {.since = child.since};
	const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	if (code == restart_status || code == shutdown_status) power(code == restart_status);
	if (window) {
		if (!person_) syslog(LOG_ERR, "the login window ended with %d", code);
		return;
	}
	if (code != 0) {
		syslog(LOG_ERR, "the desktop of %s ended with %d", person_->name.c_str(), code);
		// An accident: the same person goes on, and a locked screen stays locked.
		crashes_ = lived < 20 ? crashes_ + 1 : 1;
		if (crashes_ < 4) return;
	}
	run({"/usr/libexec/consoleuser", "clear"});
	person_.reset();
	locked_ = false;
	// One that still waits for a desktop that never came.
	stop(window_);
}

void LoginWindow::run_forever() {
	// Once per start of the computer.
	if (const auto name = first_line(auto_file); !name.empty() && access(auto_used, F_OK) != 0) {
		std::ofstream(auto_used) << name << '\n';
		person_ = find_person(name);
		if (person_) run({"/usr/sbin/createhomedir", "-u", name.c_str()});
	}
	while (!stopping) {
		if (person_ && !desktop_) start_desktop();
		else if (!person_ && !window_) show_window();
		pollfd fds[]{{wake_pipe[0], POLLIN, 0}, {window_.fd, POLLIN, 0}, {desktop_.fd, POLLIN, 0}};
		if (stopping || (poll(fds, 3, -1) < 0 && errno != EINTR)) break;
		if (fds[1].revents) read(window_);
		if (fds[2].revents) read(desktop_);
		if (fds[0].revents) {
			char some[64];
			while (::read(wake_pipe[0], some, sizeof some) > 0) {}
		}
		for (auto *child : {&window_, &desktop_}) {
			int status;
			if (*child && waitpid(child->pid, &status, WNOHANG) == child->pid) ended(*child, status);
		}
	}
	for (auto *child : {&window_, &desktop_}) {
		stop(*child);
		if (*child) waitpid(child->pid, nullptr, 0);
	}
}

} // namespace

int main(int argc, char *argv[]) {
	openlog("loginwindow", LOG_PID, LOG_DAEMON);
	if (argc < 2 || geteuid() != 0) {
		syslog(LOG_ERR, "to be run by launchd: loginwindow <program> [<argument>...]");
		return 2;
	}
	if (pipe2(wake_pipe, O_CLOEXEC | O_NONBLOCK) != 0) return 1;
	const auto wake = [](int s) {
		if (s != SIGCHLD) stopping = 1;
		const int saved = errno;
		[[maybe_unused]] const auto n = write(wake_pipe[1], "", 1);
		errno = saved;
	};
	for (const int s : {SIGCHLD, SIGTERM, SIGINT, SIGHUP}) signal(s, wake);
	signal(SIGPIPE, SIG_IGN);
	LoginWindow(std::vector<char *>(argv + 1, argv + argc)).run_forever();
	return 0;
}
