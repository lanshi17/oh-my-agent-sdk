// Runtime interface implementation: POSIX subprocess transport, JSON-RPC framing,
// reader/stderr pumps, subscriptions and request correlation.
module;

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#ifdef __APPLE__
#include <crt_externs.h>
#endif
#include <deque>
#include <exception>
#include <filesystem>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <random>
#include <set>
#include <signal.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

module oh_my_agent_sdk.runtime.client;

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.errors;
import oh_my_agent_sdk.domain.models;

#ifdef __APPLE__
[[nodiscard]] char** process_environ() { return *_NSGetEnviron(); }
#else
[[nodiscard]] char** process_environ() { return ::environ; }
#endif

namespace oh_my_agent_sdk::runtime {

namespace {

using Clock = std::chrono::steady_clock;
using cppan::Json;
using domain::HarnessError;
using domain::IncomingRequest;
using domain::JsonObject;
using domain::JsonValue;
using domain::Notification;
using domain::JsonRpcError;
using domain::SdkProtocolError;
using domain::TimeoutError;
using domain::TransportClosedError;
using domain::ValidationError;

[[nodiscard]] Clock::duration seconds_duration(double seconds) {
  return std::chrono::duration_cast<Clock::duration>(
      std::chrono::duration<double>(std::max(0.0, seconds)));
}

// ---------------------------------------------------------------------------
// Small utilities
// ---------------------------------------------------------------------------

[[nodiscard]] std::string trim_whitespace(std::string_view text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return std::string(text.substr(begin, end - begin));
}

[[nodiscard]] std::string rstrip_whitespace(std::string_view text) {
  std::size_t end = text.size();
  while (end > 0 &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return std::string(text.substr(0, end));
}

[[nodiscard]] std::string expand_user(
    const std::string& path, const std::map<std::string, std::string>& env) {
  if (path.empty() || path.front() != '~') return path;
  const bool bare = path.size() == 1 || path[1] == '/';
  if (!bare) return path;  // ~user expansion is not needed for SDK config.
  const std::string* home = nullptr;
  const auto found = env.find("HOME");
  if (found != env.end()) home = &found->second;
  if (home == nullptr) return path;
  return *home + path.substr(1);
}

[[nodiscard]] std::string resolve_path(const std::string& path) {
  std::error_code error;
  const std::filesystem::path input(path);
  const std::filesystem::path absolute = std::filesystem::absolute(input, error);
  const std::filesystem::path candidate = error ? input : absolute;
  const std::filesystem::path canonical =
      std::filesystem::weakly_canonical(candidate, error);
  if (!error) return canonical.string();
  return candidate.lexically_normal().string();
}

[[nodiscard]] std::map<std::string, std::string> current_environment() {
  std::map<std::string, std::string> env;
  char** entries = process_environ();
  if (entries == nullptr) return env;
  for (char** entry = entries; *entry != nullptr; ++entry) {
    const std::string_view text(*entry);
    const std::size_t equals = text.find('=');
    if (equals == std::string_view::npos) continue;
    env.insert_or_assign(std::string(text.substr(0, equals)),
                         std::string(text.substr(equals + 1)));
  }
  return env;
}

[[nodiscard]] std::map<std::string, std::string> merged_environment(
    const std::map<std::string, std::string>& overrides) {
  auto env = current_environment();
  for (const auto& [key, value] : overrides) env.insert_or_assign(key, value);
  return env;
}

[[nodiscard]] std::optional<std::string> find_in_path(
    const std::string& program, const std::string& path_value) {
  std::size_t start = 0;
  while (start <= path_value.size()) {
    const std::size_t colon = path_value.find(':', start);
    const std::string directory =
        colon == std::string::npos
            ? path_value.substr(start)
            : path_value.substr(start, colon - start);
    std::filesystem::path candidate =
        directory.empty() ? std::filesystem::path(program)
                          : std::filesystem::path(directory) / program;
    std::error_code error;
    if (::access(candidate.c_str(), X_OK) == 0 &&
        !std::filesystem::is_directory(candidate, error)) {
      return candidate.string();
    }
    if (colon == std::string::npos) break;
    start = colon + 1;
  }
  return std::nullopt;
}

[[nodiscard]] std::string resolve_executable(
    const std::string& program,
    const std::map<std::string, std::string>& env) {
  if (program.empty()) {
    throw std::runtime_error("launch command must not be empty");
  }
  if (program.find('/') != std::string::npos) {
    if (::access(program.c_str(), X_OK) != 0) {
      throw std::runtime_error("Cannot execute " + program + ": " +
                               std::strerror(errno));
    }
    std::error_code error;
    if (std::filesystem::is_directory(program, error)) {
      throw std::runtime_error("Cannot execute " + program + ": " +
                               std::strerror(EISDIR));
    }
    return program;
  }
  const auto path = env.find("PATH");
  const std::string path_value =
      path == env.end() ? "/usr/local/bin:/usr/bin:/bin" : path->second;
  const auto found = find_in_path(program, path_value);
  if (!found.has_value()) {
    throw std::runtime_error("No such file or directory: " + program);
  }
  return *found;
}

[[nodiscard]] std::string uuid4_string() {
  static std::mutex mutex;
  static std::mt19937_64 engine([] {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device()};
    return std::mt19937_64(seed);
  }());
  unsigned char bytes[16];
  {
    std::lock_guard<std::mutex> lock(mutex);
    for (std::size_t i = 0; i < sizeof bytes; i += 8) {
      const std::uint64_t value = engine();
      for (std::size_t j = 0; j < 8 && i + j < sizeof bytes; ++j) {
        bytes[i + j] = static_cast<unsigned char>((value >> (8 * j)) & 0xFF);
      }
    }
  }
  bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | 0x40);
  bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);
  char buffer[37];
  std::snprintf(
      buffer, sizeof buffer,
      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
      bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
      bytes[14], bytes[15]);
  return std::string(buffer);
}

class Fd {
 public:
  Fd() = default;
  explicit Fd(int fd) : fd_(fd) {}
  ~Fd() { reset(); }
  Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  Fd& operator=(Fd&& other) noexcept {
    if (this != &other) {
      reset();
      fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
  }
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;

  [[nodiscard]] int get() const noexcept { return fd_; }
  [[nodiscard]] int release() noexcept { return std::exchange(fd_, -1); }
  void reset(int fd = -1) noexcept {
    if (fd_ >= 0) ::close(fd_);
    fd_ = fd;
  }

 private:
  int fd_ = -1;
};

// ---------------------------------------------------------------------------
// Queue errors and item queues
// ---------------------------------------------------------------------------

struct QueueError {
  enum class Kind { TransportClosed, Timeout, JsonRpc, Protocol, Exception };
  Kind kind = Kind::TransportClosed;
  std::string message;
  std::optional<std::int64_t> code;
  Json data = Json::null();
  std::exception_ptr exception;

  [[noreturn]] void raise() const {
    switch (kind) {
      case Kind::TransportClosed:
        throw TransportClosedError(message);
      case Kind::Timeout:
        throw TimeoutError(message);
      case Kind::JsonRpc:
        throw JsonRpcError(code, message, data);
      case Kind::Protocol:
        throw SdkProtocolError(message);
      case Kind::Exception:
        if (exception) std::rethrow_exception(exception);
        throw HarnessError(message);
    }
    throw HarnessError("unknown queue error");
  }
};

[[nodiscard]] QueueError transport_error(std::string message) {
  QueueError error;
  error.kind = QueueError::Kind::TransportClosed;
  error.message = std::move(message);
  return error;
}

[[nodiscard]] QueueError exception_error(std::exception_ptr exception) {
  QueueError error;
  error.kind = QueueError::Kind::Exception;
  error.message = "runtime callback failed";
  error.exception = exception;
  return error;
}

template <typename T>
struct QueueItem {
  std::optional<T> value;
  std::optional<QueueError> error;
};

template <typename T>
class ItemQueue {
 public:
  void push(T value) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      items_.push_back(QueueItem<T>{std::move(value), std::nullopt});
    }
    cv_.notify_one();
  }

  void push_error(QueueError error) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      items_.push_back(QueueItem<T>{std::nullopt, std::move(error)});
    }
    cv_.notify_all();
  }

  T pop() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] { return !items_.empty(); });
    QueueItem<T> item = std::move(items_.front());
    items_.pop_front();
    return unwrap(std::move(item));
  }

  std::optional<T> pop_for(std::optional<double> timeout_seconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto ready = [&] { return !items_.empty(); };
    if (timeout_seconds.has_value()) {
      if (*timeout_seconds <= 0.0) {
        if (!ready()) return std::nullopt;
      } else if (!cv_.wait_for(
                     lock, std::chrono::duration<double>(*timeout_seconds),
                     ready)) {
        return std::nullopt;
      }
    } else {
      cv_.wait(lock, ready);
    }
    QueueItem<T> item = std::move(items_.front());
    items_.pop_front();
    return unwrap(std::move(item));
  }

  std::optional<T> pop_nowait() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (items_.empty()) return std::nullopt;
    QueueItem<T> item = std::move(items_.front());
    items_.pop_front();
    return unwrap(std::move(item));
  }

  std::size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.size();
  }

 private:
  static T unwrap(QueueItem<T>&& item) {
    if (item.error.has_value()) item.error->raise();
    return std::move(*item.value);
  }

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<QueueItem<T>> items_;
};

}  // namespace

namespace detail {

struct NotificationQueue {
  ItemQueue<domain::Notification> items;
};

struct ProcessHandle {
  pid_t pid = -1;
  int stdin_fd = -1;
  int stdout_fd = -1;
  int stderr_fd = -1;
  std::mutex write_mutex;
  std::mutex status_mutex;
  bool reaped = false;
  int exit_code = 0;
  std::atomic<bool> stop{false};
  std::atomic<bool> stderr_done{false};
  std::thread reader_thread;
  std::thread stderr_thread;

  ~ProcessHandle() {
    stop.store(true);
    if (pid > 0) {
      if (!poll().has_value()) {
        ::kill(pid, SIGKILL);
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        std::lock_guard<std::mutex> lock(status_mutex);
        reaped = true;
        exit_code = decode_status(status);
      }
    }
    if (reader_thread.joinable()) reader_thread.join();
    if (stderr_thread.joinable()) stderr_thread.join();
    if (stdin_fd >= 0) ::close(stdin_fd);
    if (stdout_fd >= 0) ::close(stdout_fd);
    if (stderr_fd >= 0) ::close(stderr_fd);
  }

  ProcessHandle() = default;
  ProcessHandle(const ProcessHandle&) = delete;
  ProcessHandle& operator=(const ProcessHandle&) = delete;

  [[nodiscard]] static int decode_status(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return -WTERMSIG(status);
    return 0;
  }

  [[nodiscard]] std::optional<int> poll() {
    std::lock_guard<std::mutex> lock(status_mutex);
    if (reaped) return exit_code;
    int status = 0;
    const pid_t result = ::waitpid(pid, &status, WNOHANG);
    if (result == pid) {
      reaped = true;
      exit_code = decode_status(status);
      return exit_code;
    }
    if (result < 0 && errno == ECHILD) {
      reaped = true;
      return exit_code;
    }
    return std::nullopt;
  }

  [[nodiscard]] bool wait_for(std::optional<double> timeout_seconds) {
    std::optional<Clock::time_point> deadline;
    if (timeout_seconds.has_value()) {
      deadline = Clock::now() + seconds_duration(*timeout_seconds);
    }
    while (!poll().has_value()) {
      if (deadline.has_value() && Clock::now() >= *deadline) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }

  void terminate_process() noexcept {
    if (pid > 0 && ::kill(pid, SIGTERM) != 0 && errno != ESRCH) {
    }
  }

  void kill_process() noexcept {
    if (pid > 0 && ::kill(pid, SIGKILL) != 0 && errno != ESRCH) {
    }
  }

  [[nodiscard]] bool write_line(
      const std::string& line, std::string& error) {
    std::lock_guard<std::mutex> lock(write_mutex);
    if (stdin_fd < 0) {
      error = "stdin is closed";
      return false;
    }
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    sigset_t previous;
    pthread_sigmask(SIG_BLOCK, &blocked, &previous);
    bool written = true;
    std::size_t offset = 0;
    while (offset < line.size()) {
      const ssize_t count =
          ::write(stdin_fd, line.data() + offset, line.size() - offset);
      if (count > 0) {
        offset += static_cast<std::size_t>(count);
        continue;
      }
      if (count < 0 && errno == EINTR) continue;
      error = count < 0 ? std::strerror(errno) : "short write";
      if (count < 0 && errno == EPIPE) {
        const timespec zero{0, 0};
        sigtimedwait(&blocked, nullptr, &zero);
      }
      written = false;
      break;
    }
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    return written;
  }

  [[nodiscard]] bool close_stdin(std::string& error) {
    std::lock_guard<std::mutex> lock(write_mutex);
    if (stdin_fd < 0) return true;
    const int fd = std::exchange(stdin_fd, -1);
    if (::close(fd) != 0) {
      error = std::strerror(errno);
      return false;
    }
    return true;
  }
};

struct Subscriber {
  std::shared_ptr<NotificationQueue> notifications;
  NotificationFilter filter;
};

struct QuestionCompletion {
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;

  void mark_done() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      done = true;
    }
    cv.notify_all();
  }

  [[nodiscard]] bool wait_until(Clock::time_point deadline) {
    std::unique_lock<std::mutex> lock(mutex);
    return cv.wait_until(lock, deadline, [&] { return done; });
  }
};

struct QuestionTask {
  std::shared_ptr<CancellationToken> token;
  std::shared_ptr<QuestionCompletion> completion;
  std::thread::id thread_id;
};

struct ClientState : std::enable_shared_from_this<ClientState> {
  ClientState(
      HarnessConfig config_value,
      std::optional<std::vector<std::string>> launch_args_value)
      : config(std::move(config_value)),
        launch_args(std::move(launch_args_value)),
        request_timeout_seconds(config.request_timeout_seconds) {}

  HarnessConfig config;
  std::optional<std::vector<std::string>> launch_args;

  std::mutex lifecycle_mutex;
  mutable std::mutex mutex;
  bool closing = false;
  std::map<std::string, std::shared_ptr<ItemQueue<Json>>> responses;
  ItemQueue<Notification> notifications;
  std::map<std::string, std::shared_ptr<Subscriber>> subscribers;
  std::map<std::string, std::string> session_parents;
  ItemQueue<IncomingRequest> requests;
  std::map<std::string, std::shared_ptr<QuestionTask>> question_tasks;
  UserQuestionHandler user_question_handler;
  mutable std::mutex timeout_mutex;
  std::optional<double> request_timeout_seconds;

  std::atomic<std::shared_ptr<ProcessHandle>> process;

  std::mutex stderr_mutex;
  std::condition_variable stderr_cv;
  std::deque<std::string> stderr_lines;

  void start();
  void close() noexcept;
  InitializeResponse initialize(const InitializeOptions& options);
  std::string session_prompt(
      const std::string& session_id,
      const std::vector<JsonObject>& content_blocks,
      const PromptOptions& options);
  void resume_session(
      const std::string& session_id,
      std::optional<ResumeSessionOptions> options);
  QueryResponse session_query(
      const std::string& session_id,
      const std::vector<JsonObject>& content_blocks,
      const std::optional<std::string>& time_zone);
  std::string get_working_directory(const std::string& session_id);
  std::string set_working_directory(
      const std::string& session_id, const std::string& path);
  JsonValue request(
      const std::string& method, const JsonValue& params,
      const RequestOptions& options);
  JsonValue request_raw(
      const std::string& method, const JsonValue& params,
      const RequestOptions& options);
  void notify(const std::string& method, const JsonValue& params);
  void respond(const JsonValue& request_id, const JsonValue& result);
  void respond_error(
      const JsonValue& request_id, std::int64_t code,
      const std::string& message, const JsonValue& data);
  NotificationSubscription subscribe_notifications(NotificationFilter filter);
  NotificationSubscription subscribe_session_notifications(
      const std::string& session_id);
  std::optional<SavedRoute> saved_route(double timeout_seconds);
  void set_request_timeout(std::optional<double> timeout_seconds);
  [[nodiscard]] std::optional<double> current_request_timeout() const;
  [[nodiscard]] std::size_t pending_request_count() const;
  [[nodiscard]] std::size_t active_subscription_count() const;
  [[nodiscard]] std::size_t pending_notification_count() const;
  [[nodiscard]] long process_id() const;
  [[nodiscard]] bool is_running() const;

  void unsubscribe(const std::string& subscription_id);
  [[nodiscard]] bool belongs_to_session_tree(
      const Notification& notification, const std::string& root);
  [[nodiscard]] bool session_is_descendant_of(
      std::string current, const std::string& root);

  void append_stderr(std::string line);
  [[nodiscard]] std::string runtime_diagnostics();
  [[nodiscard]] std::string runtime_closed_message(const std::string& reason);
  void fail_waiters(QueueError error);

  void reader_loop(ProcessHandle* process_handle);
  void stderr_loop(ProcessHandle* process_handle);
  void process_stdout_lines(std::string& buffer, bool flush);
  void handle_stdout_line(const std::string& line);
  void handle_message(const Json& message);
  void start_user_question(
      const IncomingRequest& incoming, const UserQuestionHandler& handler);

  [[nodiscard]] std::vector<std::string> resolve_dsh_launch(
      const std::map<std::string, std::string>& env);
  [[nodiscard]] std::vector<std::string> default_launch_args(
      std::map<std::string, std::string>& env);
  [[nodiscard]] std::shared_ptr<ProcessHandle> current_process() const {
    return process.load();
  }
  void send_message(const Json& message);
  void write_process_message(
      const std::shared_ptr<ProcessHandle>& process_handle,
      const Json& message);
};

// ---------------------------------------------------------------------------
// Process spawning and capture
// ---------------------------------------------------------------------------

namespace {

struct SpawnedProcess {
  pid_t pid = -1;
  int stdin_fd = -1;
  int stdout_fd = -1;
  int stderr_fd = -1;
};

[[nodiscard]] SpawnedProcess spawn_process(
    const std::vector<std::string>& args,
    const std::map<std::string, std::string>& env,
    const std::optional<std::string>& cwd, bool want_stdin,
    bool want_stderr) {
  if (args.empty()) throw std::runtime_error("launch command must not be empty");
  const std::string executable = resolve_executable(args[0], env);
  if (cwd.has_value()) {
    std::error_code error;
    if (!std::filesystem::is_directory(*cwd, error)) {
      throw std::runtime_error("runtime cwd is not a directory: " + *cwd);
    }
  }

  std::vector<std::string> argv_storage = args;
  std::vector<char*> argv;
  argv.reserve(argv_storage.size() + 1);
  for (std::string& argument : argv_storage) {
    argv.push_back(argument.data());
  }
  argv.push_back(nullptr);

  std::vector<std::string> env_storage;
  env_storage.reserve(env.size());
  for (const auto& [key, value] : env) {
    env_storage.push_back(key + "=" + value);
  }
  std::vector<char*> envp;
  envp.reserve(env_storage.size() + 1);
  for (std::string& entry : env_storage) envp.push_back(entry.data());
  envp.push_back(nullptr);

  Fd stdin_read;
  Fd stdin_write;
  Fd stdout_read;
  Fd stdout_write;
  Fd stderr_read;
  Fd stderr_write;
  Fd null_in;
  Fd null_err;

  auto open_pipe = [](Fd& read_end, Fd& write_end) {
    int fds[2] = {-1, -1};
    if (::pipe(fds) != 0) {
      throw std::runtime_error(std::string("pipe failed: ") +
                               std::strerror(errno));
    }
    for (const int fd : fds) {
      if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        throw std::runtime_error(std::string("fcntl failed: ") +
                                 std::strerror(errno));
      }
    }
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
  };

  if (want_stdin) {
    open_pipe(stdin_read, stdin_write);
  } else {
    const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      throw std::runtime_error(std::string("open /dev/null failed: ") +
                               std::strerror(errno));
    }
    null_in.reset(fd);
  }
  open_pipe(stdout_read, stdout_write);
  if (want_stderr) {
    open_pipe(stderr_read, stderr_write);
  } else {
    const int fd = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
      throw std::runtime_error(std::string("open /dev/null failed: ") +
                               std::strerror(errno));
    }
    null_err.reset(fd);
  }

  const int child_stdin = want_stdin ? stdin_read.get() : null_in.get();
  const int child_stdout = stdout_write.get();
  const int child_stderr = want_stderr ? stderr_write.get() : null_err.get();
  int close_in_child[] = {
      stdin_read.get(),  stdin_write.get(), stdout_read.get(),
      stdout_write.get(), stderr_read.get(), stderr_write.get(),
      null_in.get(),     null_err.get(),
  };
  int error_pipe[2] = {-1, -1};
  if (::pipe(error_pipe) != 0) {
    throw std::runtime_error(std::string("pipe failed: ") +
                             std::strerror(errno));
  }
  Fd error_read(error_pipe[0]);
  Fd error_write(error_pipe[1]);
  for (const int fd : error_pipe) {
    if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
      throw std::runtime_error(std::string("fcntl failed: ") +
                               std::strerror(errno));
    }
  }

  const pid_t pid = ::fork();
  if (pid < 0) {
    throw std::runtime_error(std::string("fork failed: ") +
                             std::strerror(errno));
  }
  if (pid == 0) {
    if (::dup2(child_stdin, STDIN_FILENO) < 0 ||
        ::dup2(child_stdout, STDOUT_FILENO) < 0 ||
        ::dup2(child_stderr, STDERR_FILENO) < 0) {
      const int failure = errno;
      const ssize_t ignored =
          ::write(error_write.get(), &failure, sizeof failure);
      (void)ignored;
      ::_exit(127);
    }
    ::fcntl(STDIN_FILENO, F_SETFD, 0);
    ::fcntl(STDOUT_FILENO, F_SETFD, 0);
    ::fcntl(STDERR_FILENO, F_SETFD, 0);
    for (const int fd : close_in_child) {
      if (fd > STDERR_FILENO) ::close(fd);
    }
    if (cwd.has_value() && ::chdir(cwd->c_str()) != 0) {
      const int failure = errno;
      const ssize_t ignored =
          ::write(error_write.get(), &failure, sizeof failure);
      (void)ignored;
      ::_exit(127);
    }
    ::execve(executable.c_str(), argv.data(), envp.data());
    const int failure = errno;
    const ssize_t ignored =
        ::write(error_write.get(), &failure, sizeof failure);
    (void)ignored;
    ::_exit(127);
  }

  error_write.reset();
  int exec_failure = 0;
  ssize_t status_bytes = 0;
  do {
    status_bytes =
        ::read(error_read.get(), &exec_failure, sizeof exec_failure);
  } while (status_bytes < 0 && errno == EINTR);
  error_read.reset();
  if (status_bytes > 0) {
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (status_bytes != static_cast<ssize_t>(sizeof exec_failure)) {
      throw std::runtime_error("Failed to read runtime exec status for " +
                               executable);
    }
    throw std::runtime_error("Cannot execute " + executable + ": " +
                             std::strerror(exec_failure));
  }
  if (status_bytes < 0) {
    const int read_failure = errno;
    ::kill(pid, SIGKILL);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    throw std::runtime_error(std::string("Failed to confirm runtime exec for ") +
                             executable + ": " + std::strerror(read_failure));
  }

  SpawnedProcess spawned;
  spawned.pid = pid;
  spawned.stdin_fd = want_stdin ? stdin_write.release() : -1;
  spawned.stdout_fd = stdout_read.release();
  spawned.stderr_fd = want_stderr ? stderr_read.release() : -1;
  return spawned;
}

struct CaptureResult {
  int exit_code = -1;
  std::string output;
};

[[nodiscard]] std::optional<CaptureResult> run_capture(
    const std::vector<std::string>& args,
    const std::map<std::string, std::string>& env,
    const std::optional<std::string>& cwd, double timeout_seconds) {
  SpawnedProcess spawned;
  try {
    spawned = spawn_process(args, env, cwd, false, false);
  } catch (...) {
    return std::nullopt;
  }
  Fd stdout_fd(spawned.stdout_fd);
  const auto deadline =
      Clock::now() +
      std::chrono::duration<double>(std::max(0.0, timeout_seconds));
  std::string output;
  bool timed_out = false;
  while (true) {
    const double remaining =
        std::chrono::duration<double>(deadline - Clock::now()).count();
    if (remaining <= 0.0) {
      timed_out = true;
      break;
    }
    pollfd descriptor{spawned.stdout_fd, POLLIN, 0};
    const int milliseconds = static_cast<int>(
        std::clamp(remaining * 1000.0, 1.0, 100.0));
    const int ready = ::poll(&descriptor, 1, milliseconds);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (ready == 0) continue;
    char buffer[4096];
    const ssize_t count = ::read(spawned.stdout_fd, buffer, sizeof buffer);
    if (count > 0) {
      output.append(buffer, static_cast<std::size_t>(count));
    } else if (count == 0) {
      break;
    } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
      break;
    }
  }
  stdout_fd.reset();
  if (timed_out) {
    ::kill(spawned.pid, SIGKILL);
    int status = 0;
    while (::waitpid(spawned.pid, &status, 0) < 0 && errno == EINTR) {
    }
    return std::nullopt;
  }
  int status = 0;
  bool exited = false;
  while (true) {
    const pid_t result = ::waitpid(spawned.pid, &status, WNOHANG);
    if (result == spawned.pid) {
      exited = true;
      break;
    }
    if (result < 0) {
      if (errno == EINTR) continue;
      break;
    }
    const double remaining =
        std::chrono::duration<double>(deadline - Clock::now()).count();
    if (remaining <= 0.0) break;
    std::this_thread::sleep_for(
        std::chrono::milliseconds(static_cast<int>(std::clamp(
            remaining * 1000.0, 1.0, 10.0))));
  }
  if (!exited) {
    ::kill(spawned.pid, SIGKILL);
    while (::waitpid(spawned.pid, &status, 0) < 0 && errno == EINTR) {
    }
    return std::nullopt;
  }
  CaptureResult result;
  if (WIFEXITED(status)) {
    result.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    result.exit_code = -WTERMSIG(status);
  }
  result.output = std::move(output);
  return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// Diagnostics, launch resolution
// ---------------------------------------------------------------------------

void ClientState::append_stderr(std::string line) {
  {
    std::lock_guard<std::mutex> lock(stderr_mutex);
    if (stderr_lines.size() >= 400) stderr_lines.pop_front();
    stderr_lines.push_back(std::move(line));
  }
  stderr_cv.notify_all();
}

std::string ClientState::runtime_diagnostics() {
  std::vector<std::string> parts;
  const auto process_handle = process.load();
  if (process_handle != nullptr) {
    const auto code = process_handle->poll();
    if (code.has_value()) {
      if (!process_handle->stderr_done.load()) {
        std::unique_lock<std::mutex> lock(stderr_mutex);
        stderr_cv.wait_for(lock, std::chrono::milliseconds(100), [&] {
          return process_handle->stderr_done.load();
        });
      }
      parts.push_back("exit code: " + std::to_string(*code));
    }
  }
  {
    std::lock_guard<std::mutex> lock(stderr_mutex);
    if (!stderr_lines.empty()) {
      std::string tail;
      bool first = true;
      for (const std::string& line : stderr_lines) {
        if (!first) tail += '\n';
        first = false;
        tail += line;
      }
      parts.push_back("stderr tail:\n" + tail);
    }
  }
  std::string diagnostics;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i != 0) diagnostics += '\n';
    diagnostics += parts[i];
  }
  return diagnostics;
}

std::string ClientState::runtime_closed_message(const std::string& reason) {
  const std::string diagnostics = runtime_diagnostics();
  return diagnostics.empty() ? reason : reason + "\n" + diagnostics;
}

std::vector<std::string> ClientState::resolve_dsh_launch(
    const std::map<std::string, std::string>& env) {
  if (config.runtime_command.has_value()) {
    if (config.runtime_command->empty()) {
      throw std::invalid_argument("runtime_command must not be empty");
    }
    return *config.runtime_command;
  }
  if (config.dsh_bin.has_value()) {
    const std::string requested = trim_whitespace(*config.dsh_bin);
    if (requested.empty()) {
      throw std::invalid_argument(
          "HarnessConfig requires a non-empty dsh_bin");
    }
    const std::string expanded = expand_user(requested, env);
    const std::filesystem::path path(expanded);
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (path.is_absolute() || exists ||
        requested.find('/') != std::string::npos ||
        requested.find('\\') != std::string::npos) {
      return {resolve_path(expanded)};
    }
    return {requested};
  }
  const auto path_entry = env.find("PATH");
  const std::string path_value = path_entry == env.end()
                                     ? "/usr/local/bin:/usr/bin:/bin"
                                     : path_entry->second;
  const auto executable = find_in_path("dsh-pi", path_value);
  if (!executable.has_value()) {
    throw std::runtime_error(
        "Unable to locate the `dsh-pi` runtime. Install the "
        "oh-my-agent-sdk platform wheel, install "
        "@deepseek-harness-pi/dsh-pi, or pass dsh_bin explicitly.");
  }
  return {*executable};
}

std::vector<std::string> ClientState::default_launch_args(
    std::map<std::string, std::string>& env) {
  std::vector<std::string> args = resolve_dsh_launch(env);
  if (config.dsh_home.has_value()) {
    if (trim_whitespace(*config.dsh_home).empty()) {
      throw std::invalid_argument(
          "HarnessConfig requires a non-empty dsh_home");
    }
    env["DSH_HOME"] =
        resolve_path(expand_user(*config.dsh_home, env));
  }
  args.push_back("--profile");
  args.push_back(config.profile);
  for (const std::string& patch : config.patches) {
    args.push_back("--patch");
    args.push_back(resolve_path(expand_user(patch, env)));
  }
  return args;
}

// ---------------------------------------------------------------------------
// Message framing and dispatch
// ---------------------------------------------------------------------------

void ClientState::write_process_message(
    const std::shared_ptr<ProcessHandle>& process_handle,
    const Json& message) {
  std::string line = cppan::dump(message);
  line.push_back('\n');
  std::string error;
  if (!process_handle->write_line(line, error)) {
    throw TransportClosedError(
        runtime_closed_message("Failed to write to dsh runtime"));
  }
}

void ClientState::send_message(const Json& message) {
  const auto process_handle = current_process();
  if (process_handle == nullptr) {
    throw TransportClosedError("dsh runtime is not running");
  }
  write_process_message(process_handle, message);
}

void ClientState::fail_waiters(QueueError error) {
  std::vector<std::shared_ptr<ItemQueue<Json>>> waiters;
  std::vector<std::shared_ptr<Subscriber>> subscriber_snapshot;
  std::vector<std::shared_ptr<QuestionTask>> tasks;
  {
    std::lock_guard<std::mutex> lock(mutex);
    waiters.reserve(responses.size());
    for (const auto& [id, waiter] : responses) waiters.push_back(waiter);
    responses.clear();
    subscriber_snapshot.reserve(subscribers.size());
    for (const auto& [id, subscriber] : subscribers) {
      subscriber_snapshot.push_back(subscriber);
    }
    subscribers.clear();
    tasks.reserve(question_tasks.size());
    for (const auto& [id, task] : question_tasks) tasks.push_back(task);
  }
  for (const auto& task : tasks) task->token->set();
  for (const auto& waiter : waiters) waiter->push_error(error);
  for (const auto& subscriber : subscriber_snapshot) {
    subscriber->notifications->items.push_error(error);
  }
  notifications.push_error(error);
  requests.push_error(std::move(error));
}

void ClientState::process_stdout_lines(std::string& buffer, bool flush) {
  while (true) {
    const std::size_t newline = buffer.find('\n');
    if (newline == std::string::npos) break;
    std::string line = buffer.substr(0, newline);
    buffer.erase(0, newline + 1);
    handle_stdout_line(line);
  }
  if (flush && !buffer.empty()) {
    handle_stdout_line(buffer);
    buffer.clear();
  }
}

void ClientState::handle_stdout_line(const std::string& line) {
  if (trim_whitespace(line).empty()) return;
  Json message;
  try {
    message = cppan::parse(line);
  } catch (const cppan::JsonError&) {
    return;
  }
  handle_message(message);
}

namespace {

[[nodiscard]] bool is_jsonrpc_id(const Json& value) {
  return value.is_string() || value.is_integer();
}

[[nodiscard]] std::string jsonrpc_id_key(const Json& value) {
  if (value.is_string()) return value.as_string();
  return std::to_string(value.as_int());
}

[[nodiscard]] std::string python_string(const Json& value) {
  if (value.is_string()) return value.as_string();
  if (value.is_null()) return "None";
  if (value.is_bool()) return value.as_bool() ? "True" : "False";
  if (value.is_integer()) return std::to_string(value.as_int());
  if (value.is_real()) return cppan::format_real(value.as_real());
  return cppan::dump(value);
}

}  // namespace

void ClientState::handle_message(const Json& message) {
  if (!message.is_object()) return;
  const Json* id = message.find("id");
  const Json* method = message.find("method");
  const bool id_present = id != nullptr && is_jsonrpc_id(*id);
  const bool method_present = method != nullptr && method->is_string();

  if (id_present && method_present) {
    const Json* params = message.find("params");
    const Json payload =
        params != nullptr && params->is_object() ? *params : Json::object();
    IncomingRequest request{*id, method->as_string(), payload};
    UserQuestionHandler handler;
    {
      std::lock_guard<std::mutex> lock(mutex);
      handler = user_question_handler;
    }
    if (request.method == "user-question/ask" && handler) {
      start_user_question(request, handler);
    } else {
      requests.push(std::move(request));
    }
    return;
  }

  if (id_present) {
    std::shared_ptr<ItemQueue<Json>> waiter;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto found = responses.find(jsonrpc_id_key(*id));
      if (found != responses.end()) {
        waiter = found->second;
        responses.erase(found);
      }
    }
    if (waiter == nullptr) return;
    const Json* error = message.find("error");
    if (error != nullptr && error->is_object()) {
      QueueError failure;
      failure.kind = QueueError::Kind::JsonRpc;
      const Json* code = error->find("code");
      if (code != nullptr && code->is_integer()) {
        failure.code = code->as_int();
      }
      const Json* text = error->find("message");
      failure.message = text == nullptr ? "JSON-RPC error"
                                        : python_string(*text);
      const Json* data = error->find("data");
      failure.data = data == nullptr ? Json::null() : *data;
      waiter->push_error(std::move(failure));
    } else {
      const Json* result = message.find("result");
      waiter->push(result == nullptr ? Json::null() : *result);
    }
    return;
  }

  if (!method_present) return;
  const Json* params = message.find("params");
  Notification notification{
      method->as_string(),
      params != nullptr && params->is_object() ? *params : Json::object()};

  std::vector<std::pair<std::string, std::shared_ptr<Subscriber>>> snapshot;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (notification.method == "user-question.cancelled") {
      const Json* request_id = notification.payload.find("requestId");
      std::optional<std::string> key;
      if (request_id != nullptr && is_jsonrpc_id(*request_id)) {
        key = jsonrpc_id_key(*request_id);
      }
      if (key.has_value()) {
        const auto found = question_tasks.find(*key);
        if (found != question_tasks.end()) found->second->token->set();
      }
    }
    if (notification.method == "subagent.started") {
      const Json* parent =
          notification.payload.find("parentSessionId");
      const Json* child =
          notification.payload.find("childSessionId");
      if (parent != nullptr && parent->is_string() &&
          !parent->as_string().empty() && child != nullptr &&
          child->is_string() && !child->as_string().empty() &&
          parent->as_string() != child->as_string()) {
        session_parents[child->as_string()] = parent->as_string();
      }
    }
    snapshot.reserve(subscribers.size());
    for (const auto& [subscription_id, subscriber] : subscribers) {
      snapshot.emplace_back(subscription_id, subscriber);
    }
  }
  bool delivered = false;
  for (const auto& [subscription_id, subscriber] : snapshot) {
    bool matches = false;
    try {
      matches = !subscriber->filter || subscriber->filter(notification);
    } catch (...) {
      QueueError failure = exception_error(std::current_exception());
      {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = subscribers.find(subscription_id);
        if (found != subscribers.end() && found->second == subscriber) {
          subscribers.erase(found);
        }
      }
      subscriber->notifications->items.push_error(std::move(failure));
      continue;
    }
    if (matches) {
      subscriber->notifications->items.push(notification);
      delivered = true;
    }
  }
  if (!delivered) notifications.push(notification);
}

bool ClientState::session_is_descendant_of(
    std::string current, const std::string& root) {
  std::set<std::string> visited;
  while (visited.find(current) == visited.end()) {
    if (current == root) return true;
    visited.insert(current);
    std::optional<std::string> parent;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto found = session_parents.find(current);
      if (found == session_parents.end()) return false;
      parent = found->second;
    }
    current = *parent;
  }
  return false;
}

bool ClientState::belongs_to_session_tree(
    const Notification& notification, const std::string& root) {
  const Json& payload = notification.payload;
  if (notification.method == "subagent.started" ||
      notification.method == "subagent.finished") {
    const Json* parent = payload.find("parentSessionId");
    if (parent != nullptr && parent->is_string() &&
        session_is_descendant_of(parent->as_string(), root)) {
      return true;
    }
    const Json* child = payload.find("childSessionId");
    return child != nullptr && child->is_string() &&
           child->as_string() == root;
  }
  const Json* related = payload.find("sessionId");
  return related != nullptr && related->is_string() &&
         session_is_descendant_of(related->as_string(), root);
}

void ClientState::start_user_question(
    const IncomingRequest& incoming, const UserQuestionHandler& handler) {
  auto parsed = UserQuestionRequest::from_json(incoming.payload);
  bool valid = parsed.has_value();
  if (valid) {
    for (const JsonObject& question : parsed->questions) {
      const Json* question_id = question.find("id");
      const Json* question_text = question.find("question");
      if (question_id == nullptr || !question_id->is_string() ||
          question_text == nullptr || !question_text->is_string()) {
        valid = false;
        break;
      }
    }
  }
  if (!valid) {
    respond_error(incoming.id, -32602,
                  "invalid user-question/ask parameters", Json::null());
    return;
  }
  const auto token = std::make_shared<CancellationToken>();
  const auto completion = std::make_shared<QuestionCompletion>();
  const auto task = std::make_shared<QuestionTask>(
      QuestionTask{token, completion, std::thread::id{}});
  const auto process_handle = current_process();
  UserQuestionRequest request = *parsed;
  const Json incoming_id = incoming.id;
  const auto self = shared_from_this();
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (closing) return;
    if (question_tasks.find(request.request_id) != question_tasks.end()) {
      respond_error(incoming.id, -32602,
                    "duplicate user-question requestId", Json::null());
      return;
    }
    question_tasks.emplace(request.request_id, task);
  }
  try {
    std::thread(
        [self, process_handle, request = std::move(request), handler, token,
         completion, task, incoming_id]() mutable {
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            task->thread_id = std::this_thread::get_id();
          }
          try {
            if (!token->is_set()) {
              const JsonValue result = handler(request, *token);
              std::lock_guard<std::mutex> lock(self->mutex);
              if (!token->is_set() &&
                  self->process.load() == process_handle) {
                try {
                  Json::Object fields;
                  fields.emplace_back("jsonrpc", Json::string("2.0"));
                  fields.emplace_back("id", incoming_id);
                  fields.emplace_back("result", result);
                  self->write_process_message(
                      process_handle, Json::object(std::move(fields)));
                } catch (...) {
                  token->set();
                }
              }
            }
          } catch (const std::exception& error) {
            std::lock_guard<std::mutex> lock(self->mutex);
            if (!token->is_set() &&
                self->process.load() == process_handle) {
              try {
                Json::Object error_object;
                error_object.emplace_back("code", Json::integer(-32603));
                error_object.emplace_back("message",
                                          Json::string(error.what()));
                Json::Object fields;
                fields.emplace_back("jsonrpc", Json::string("2.0"));
                fields.emplace_back("id", incoming_id);
                fields.emplace_back("error",
                                    Json::object(std::move(error_object)));
                self->write_process_message(
                    process_handle, Json::object(std::move(fields)));
              } catch (...) {
                token->set();
              }
            }
          } catch (...) {
            token->set();
          }
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            const auto found =
                self->question_tasks.find(request.request_id);
            if (found != self->question_tasks.end() &&
                found->second->token == token) {
              self->question_tasks.erase(found);
            }
          }
          completion->mark_done();
        })
        .detach();
  } catch (...) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto found = question_tasks.find(request.request_id);
      if (found != question_tasks.end() &&
          found->second->token == token) {
        question_tasks.erase(found);
      }
    }
    token->set();
    completion->mark_done();
    throw;
  }
}

// ---------------------------------------------------------------------------
// Reader and stderr loops
// ---------------------------------------------------------------------------

void ClientState::reader_loop(ProcessHandle* process_handle) {
  std::string buffer;
  bool failed = false;
  try {
    while (true) {
      const bool stopping = process_handle->stop.load();
      pollfd descriptor{process_handle->stdout_fd, POLLIN, 0};
      const int ready = ::poll(&descriptor, 1, stopping ? 0 : 100);
      if (ready < 0) {
        if (errno == EINTR) continue;
        break;
      }
      if (ready == 0) {
        if (stopping) break;
        continue;
      }
      if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) {
        if (stopping) break;
        continue;
      }
      char chunk[4096];
      const ssize_t count =
          ::read(process_handle->stdout_fd, chunk, sizeof chunk);
      if (count > 0) {
        buffer.append(chunk, static_cast<std::size_t>(count));
        process_stdout_lines(buffer, false);
      } else if (count == 0) {
        process_stdout_lines(buffer, true);
        break;
      } else if (errno != EINTR && errno != EAGAIN &&
                 errno != EWOULDBLOCK) {
        break;
      }
    }
  } catch (...) {
    failed = true;
    fail_waiters(exception_error(std::current_exception()));
  }
  if (!process_handle->stop.load()) {
    (void)failed;
    fail_waiters(transport_error(
        runtime_closed_message("dsh runtime stdout closed")));
  }
}

void ClientState::stderr_loop(ProcessHandle* process_handle) {
  std::string buffer;
  auto consume = [&](std::string_view text) {
    std::string line = rstrip_whitespace(text);
    append_stderr(line);
    if (config.on_log) {
      const std::string formatted =
          "dsh runtime[" + std::to_string(process_handle->pid) +
          "] stderr: " + line;
      try {
        config.on_log(formatted);
      } catch (...) {
      }
    }
  };
  while (true) {
    const bool stopping = process_handle->stop.load();
    pollfd descriptor{process_handle->stderr_fd, POLLIN, 0};
    const int ready = ::poll(&descriptor, 1, stopping ? 0 : 100);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (ready == 0) {
      if (stopping) break;
      continue;
    }
    if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) {
      if (stopping) break;
      continue;
    }
    char chunk[4096];
    const ssize_t count =
        ::read(process_handle->stderr_fd, chunk, sizeof chunk);
    if (count > 0) {
      buffer.append(chunk, static_cast<std::size_t>(count));
      while (true) {
        const std::size_t newline = buffer.find('\n');
        if (newline == std::string::npos) break;
        consume(std::string_view(buffer).substr(0, newline));
        buffer.erase(0, newline + 1);
      }
    } else if (count == 0) {
      if (!buffer.empty()) consume(buffer);
      break;
    } else if (errno != EINTR && errno != EAGAIN &&
               errno != EWOULDBLOCK) {
      break;
    }
  }
  {
    std::lock_guard<std::mutex> lock(stderr_mutex);
    process_handle->stderr_done.store(true);
  }
  stderr_cv.notify_all();
}

// ---------------------------------------------------------------------------
// Request/response plumbing
// ---------------------------------------------------------------------------

JsonValue ClientState::request_raw(
    const std::string& method, const JsonValue& params,
    const RequestOptions& options) {
  const std::string request_id = uuid4_string();
  const auto waiter = std::make_shared<ItemQueue<Json>>();
  {
    std::lock_guard<std::mutex> lock(mutex);
    responses.emplace(request_id, waiter);
  }
  std::optional<NotificationSubscription> temporary;
  NotificationSubscription* subscription = options.notification_subscription;
  if (options.on_notification && subscription == nullptr) {
    temporary.emplace(subscribe_notifications(options.notification_filter));
    subscription = &*temporary;
  }
  try {
    Json::Object fields;
    fields.emplace_back("jsonrpc", Json::string("2.0"));
    fields.emplace_back("id", Json::string(request_id));
    fields.emplace_back("method", Json::string(method));
    if (!params.is_null()) fields.emplace_back("params", params);
    send_message(Json::object(std::move(fields)));
  } catch (...) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      responses.erase(request_id);
    }
    if (temporary.has_value()) temporary->close();
    throw;
  }
  const std::optional<double> timeout =
      options.timeout_seconds.has_value()
          ? options.timeout_seconds
          : current_request_timeout();
  std::optional<Clock::time_point> deadline;
  if (timeout.has_value()) {
    deadline = Clock::now() + seconds_duration(*timeout);
  }
  try {
    std::optional<Json> item;
    while (true) {
      if (options.on_notification && subscription != nullptr) {
        subscription->drain(options.on_notification);
      }
      std::optional<double> wait_timeout;
      if (options.on_notification) wait_timeout = 0.05;
      if (deadline.has_value()) {
        const double remaining =
            std::chrono::duration<double>(*deadline - Clock::now()).count();
        if (remaining <= 0.0) {
          {
            std::lock_guard<std::mutex> lock(mutex);
            responses.erase(request_id);
          }
          const std::string diagnostics = runtime_diagnostics();
          const std::string suffix =
              diagnostics.empty() ? "" : "\n" + diagnostics;
          throw TimeoutError(method +
                             " timed out waiting for dsh runtime" + suffix);
        }
        if (!wait_timeout.has_value() || remaining < *wait_timeout) {
          wait_timeout = remaining;
        }
      }
      auto popped = waiter->pop_for(wait_timeout);
      if (popped.has_value()) {
        if (options.on_notification && subscription != nullptr) {
          subscription->drain(options.on_notification);
        }
        item = std::move(popped);
        break;
      }
    }
    if (temporary.has_value()) temporary->close();
    return std::move(*item);
  } catch (...) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      responses.erase(request_id);
    }
    if (temporary.has_value()) temporary->close();
    throw;
  }
}

JsonValue ClientState::request(
    const std::string& method, const JsonValue& params,
    const RequestOptions& options) {
  JsonValue result = request_raw(method, params, options);
  if (!result.is_object()) {
    throw ValidationError(method + " response must be a JSON object");
  }
  return result;
}

void ClientState::notify(const std::string& method, const JsonValue& params) {
  Json::Object message;
  message.emplace_back("jsonrpc", Json::string("2.0"));
  message.emplace_back("method", Json::string(method));
  if (!params.is_null()) message.emplace_back("params", params);
  send_message(Json::object(std::move(message)));
}

void ClientState::respond(const JsonValue& request_id,
                          const JsonValue& result) {
  Json::Object message;
  message.emplace_back("jsonrpc", Json::string("2.0"));
  message.emplace_back("id", request_id);
  message.emplace_back("result", result);
  send_message(Json::object(std::move(message)));
}

void ClientState::respond_error(
    const JsonValue& request_id, std::int64_t code,
    const std::string& message, const JsonValue& data) {
  Json::Object error;
  error.emplace_back("code", Json::integer(code));
  error.emplace_back("message", Json::string(message));
  if (!data.is_null()) error.emplace_back("data", data);
  Json::Object frame;
  frame.emplace_back("jsonrpc", Json::string("2.0"));
  frame.emplace_back("id", request_id);
  frame.emplace_back("error", Json::object(std::move(error)));
  send_message(Json::object(std::move(frame)));
}

void ClientState::unsubscribe(const std::string& subscription_id) {
  std::lock_guard<std::mutex> lock(mutex);
  subscribers.erase(subscription_id);
}

NotificationSubscription ClientState::subscribe_notifications(
    NotificationFilter filter) {
  const std::string subscription_id = uuid4_string();
  auto queue = std::make_shared<NotificationQueue>();
  {
    std::lock_guard<std::mutex> lock(mutex);
    subscribers.emplace(
        subscription_id,
        std::make_shared<Subscriber>(
            Subscriber{queue, std::move(filter)}));
  }
  return NotificationSubscription(shared_from_this(), subscription_id,
                                  queue);
}

NotificationSubscription ClientState::subscribe_session_notifications(
    const std::string& session_id) {
  const auto self = shared_from_this();
  return subscribe_notifications(
      [self, session_id](const Notification& notification) {
        return self->belongs_to_session_tree(notification, session_id);
      });
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

void ClientState::start() {
  std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
  if (process.load() != nullptr) return;
  {
    std::lock_guard<std::mutex> lock(mutex);
    session_parents.clear();
    question_tasks.clear();
    closing = false;
    user_question_handler = config.on_user_question;
  }
  auto env = merged_environment(config.env);
  std::vector<std::string> args = launch_args.has_value()
                                      ? *launch_args
                                      : default_launch_args(env);
  std::optional<std::string> cwd;
  if (config.cwd.has_value()) cwd = resolve_path(*config.cwd);
  const SpawnedProcess spawned = spawn_process(args, env, cwd, true, true);
  auto process_handle = std::make_shared<ProcessHandle>();
  process_handle->pid = spawned.pid;
  process_handle->stdin_fd = spawned.stdin_fd;
  process_handle->stdout_fd = spawned.stdout_fd;
  process_handle->stderr_fd = spawned.stderr_fd;
  process.store(process_handle);
  try {
    process_handle->reader_thread =
        std::thread([this, raw = process_handle.get()] { reader_loop(raw); });
    process_handle->stderr_thread =
        std::thread([this, raw = process_handle.get()] { stderr_loop(raw); });
  } catch (...) {
    process_handle->stop.store(true);
    process_handle->kill_process();
    if (process_handle->reader_thread.joinable()) {
      process_handle->reader_thread.join();
    }
    if (process_handle->stderr_thread.joinable()) {
      process_handle->stderr_thread.join();
    }
    process.store(nullptr);
    throw;
  }
}

void ClientState::close() noexcept {
  try {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
    std::vector<std::shared_ptr<QuestionTask>> tasks;
    {
      std::lock_guard<std::mutex> lock(mutex);
      closing = true;
      tasks.reserve(question_tasks.size());
      for (const auto& [id, task] : question_tasks) tasks.push_back(task);
    }
    for (const auto& task : tasks) task->token->set();
    const auto process_handle = process.load();
    if (process_handle == nullptr) return;
    bool shutdown_completed = false;
    try {
      RequestOptions options;
      options.timeout_seconds = config.shutdown_timeout_seconds;
      (void)request("shutdown", Json::null(), options);
      shutdown_completed = true;
    } catch (const std::exception& error) {
      append_stderr("shutdown request failed: " +
                    std::string(error.what()));
    } catch (...) {
      append_stderr("shutdown request failed: unknown error");
    }
    std::string close_error;
    if (!process_handle->close_stdin(close_error)) {
      append_stderr("stdin close failed: " + close_error);
    }
    if (shutdown_completed) {
      (void)process_handle->wait_for(config.shutdown_timeout_seconds);
    }
    if (!process_handle->poll().has_value()) {
      process_handle->terminate_process();
    }
    if (!process_handle->poll().has_value()) {
      if (!process_handle->wait_for(config.shutdown_timeout_seconds)) {
        process_handle->kill_process();
        (void)process_handle->wait_for(std::nullopt);
      }
    }
    process.store(nullptr);
    fail_waiters(transport_error(
        runtime_closed_message("dsh runtime closed")));
    process_handle->stop.store(true);
    if (process_handle->reader_thread.joinable()) {
      process_handle->reader_thread.join();
    }
    if (process_handle->stderr_thread.joinable()) {
      process_handle->stderr_thread.join();
    }
    if (process_handle->stdout_fd >= 0) {
      ::close(process_handle->stdout_fd);
      process_handle->stdout_fd = -1;
    }
    if (process_handle->stderr_fd >= 0) {
      ::close(process_handle->stderr_fd);
      process_handle->stderr_fd = -1;
    }
    const auto deadline = Clock::now() + std::chrono::milliseconds(500);
    for (const auto& task : tasks) {
      if (task->completion == nullptr) continue;
      bool current_thread = false;
      {
        std::lock_guard<std::mutex> lock(mutex);
        current_thread = task->thread_id == std::this_thread::get_id();
      }
      if (!current_thread) {
        (void)task->completion->wait_until(deadline);
      }
    }
  } catch (...) {
  }
}

// ---------------------------------------------------------------------------
// SDK operations
// ---------------------------------------------------------------------------

InitializeResponse ClientState::initialize(
    const InitializeOptions& options) {
  Json::Object payload;
  payload.emplace_back("cwd", Json::string(resolve_path(options.cwd)));
  payload.emplace_back("provider", Json::string(options.provider));
  payload.emplace_back("model", Json::string(options.model));
  if (options.approval_requests) {
    payload.emplace_back("approvalRequests", Json::boolean(true));
  }
  if (options.reasoning_effort.has_value()) {
    payload.emplace_back("reasoningEffort",
                         Json::string(*options.reasoning_effort));
  }
  if (options.max_tokens.has_value()) {
    payload.emplace_back("maxTokens",
                         Json::integer(*options.max_tokens));
  }
  bool has_handler = false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    has_handler = static_cast<bool>(user_question_handler);
  }
  if (has_handler) {
    Json::Object capabilities;
    capabilities.emplace_back("userQuestions", Json::boolean(true));
    payload.emplace_back("capabilities",
                         Json::object(std::move(capabilities)));
  }
  try {
    RequestOptions request_options;
    request_options.timeout_seconds = config.initialize_timeout_seconds;
    const JsonValue result =
        request("initialize", Json::object(std::move(payload)),
                request_options);
    auto parsed = InitializeResponse::from_json(result);
    if (!parsed.has_value()) {
      throw ValidationError("initialize response: " +
                            parsed.error().message);
    }
    return *parsed;
  } catch (const TimeoutError& error) {
    close();
    throw TimeoutError(std::string(error.what()) +
                       "\nselected dsh profile '" + config.profile + "'");
  } catch (...) {
    const std::exception_ptr failure = std::current_exception();
    close();
    const std::string diagnostics = runtime_diagnostics();
    try {
      std::rethrow_exception(failure);
    } catch (const JsonRpcError& error) {
      if (!diagnostics.empty()) {
        throw JsonRpcError(error.code(),
                           error.message() + "\n" + diagnostics,
                           error.data());
      }
      throw;
    }
  }
}

std::string ClientState::session_prompt(
    const std::string& session_id,
    const std::vector<JsonObject>& content_blocks,
    const PromptOptions& options) {
  Json::Object payload;
  payload.emplace_back("sessionId", Json::string(session_id));
  Json::Array blocks;
  blocks.reserve(content_blocks.size());
  for (const JsonObject& block : content_blocks) blocks.push_back(block);
  payload.emplace_back("contentBlocks", Json::array(std::move(blocks)));
  if (options.time_zone.has_value()) {
    payload.emplace_back("timeZone", Json::string(*options.time_zone));
  }
  RequestOptions request_options;
  request_options.on_notification = options.on_notification;
  const auto self = shared_from_this();
  request_options.notification_filter =
      [self, session_id](const Notification& notification) {
        return self->belongs_to_session_tree(notification, session_id);
      };
  request_options.notification_subscription =
      options.notification_subscription;
  const JsonValue response =
      request("session/prompt", Json::object(std::move(payload)),
              request_options);
  const Json* message_id = response.find("messageId");
  if (message_id == nullptr || !message_id->is_string()) {
    throw ValidationError(
        "session/prompt response requires a string messageId");
  }
  return message_id->as_string();
}

void ClientState::resume_session(
    const std::string& session_id,
    std::optional<ResumeSessionOptions> options) {
  Json::Object params;
  params.emplace_back("sessionId", Json::string(session_id));
  if (options.has_value() && options->permission_mode.has_value()) {
    params.emplace_back("permissionMode",
                        Json::string(*options->permission_mode));
  }
  RequestOptions request_options;
  (void)request("session/resume", Json::object(std::move(params)),
                request_options);
}

QueryResponse ClientState::session_query(
    const std::string& session_id,
    const std::vector<JsonObject>& content_blocks,
    const std::optional<std::string>& time_zone) {
  Json::Object params;
  params.emplace_back("sessionId", Json::string(session_id));
  Json::Array blocks;
  blocks.reserve(content_blocks.size());
  for (const JsonObject& block : content_blocks) blocks.push_back(block);
  params.emplace_back("contentBlocks", Json::array(std::move(blocks)));
  if (time_zone.has_value()) {
    params.emplace_back("timeZone", Json::string(*time_zone));
  }
  const JsonValue result =
      request_raw("session/query", Json::object(std::move(params)), {});
  if (result.is_object()) {
    const Json* kind = result.find("kind");
    if (kind != nullptr && kind->is_string() &&
        kind->as_string() == "prompt") {
      const Json* message_id = result.find("messageId");
      if (message_id != nullptr && message_id->is_string() &&
          !message_id->as_string().empty()) {
        return PromptReceipt{message_id->as_string()};
      }
    }
    if (kind != nullptr && kind->is_string() &&
        kind->as_string() == "command") {
      const Json* execution = result.find("execution");
      const JsonValue value =
          execution == nullptr ? Json::null() : *execution;
      auto parsed = domain::CommandExecution::from_json(value);
      if (!parsed.has_value()) {
        throw SdkProtocolError(
            "session/query returned an invalid command result");
      }
      return *parsed;
    }
  }
  throw SdkProtocolError(
      "session/query requires a prompt messageId or command execution "
      "result");
}

namespace {

[[nodiscard]] std::string require_cwd(
    const JsonValue& response, const char* method) {
  const Json* cwd = response.find("cwd");
  if (cwd == nullptr || !cwd->is_string()) {
    throw ValidationError(std::string(method) +
                          " response requires a string cwd");
  }
  return cwd->as_string();
}

}  // namespace

std::string ClientState::get_working_directory(
    const std::string& session_id) {
  Json::Object params;
  params.emplace_back("sessionId", Json::string(session_id));
  const JsonValue response =
      request("session/working-directory/get",
              Json::object(std::move(params)), {});
  return require_cwd(response, "session/working-directory/get");
}

std::string ClientState::set_working_directory(
    const std::string& session_id, const std::string& path) {
  Json::Object params;
  params.emplace_back("sessionId", Json::string(session_id));
  params.emplace_back("path", Json::string(path));
  const JsonValue response =
      request("session/working-directory/set",
              Json::object(std::move(params)), {});
  return require_cwd(response, "session/working-directory/set");
}

std::optional<SavedRoute> ClientState::saved_route(
    double timeout_seconds) {
  if (launch_args.has_value()) return std::nullopt;
  try {
    auto env = merged_environment(config.env);
    std::vector<std::string> args = resolve_dsh_launch(env);
    args.emplace_back("data");
    args.emplace_back("models");
    std::optional<std::string> cwd;
    if (config.cwd.has_value()) cwd = resolve_path(*config.cwd);
    const auto completed =
        run_capture(args, env, cwd, timeout_seconds);
    if (!completed.has_value() || completed->exit_code != 0) {
      return std::nullopt;
    }
    Json rows;
    try {
      rows = cppan::parse(completed->output);
    } catch (const cppan::JsonError&) {
      return std::nullopt;
    }
    if (!rows.is_array()) return std::nullopt;
    for (const Json& row : rows.as_array()) {
      if (!row.is_object()) continue;
      const Json* is_default = row.find("default");
      const Json* provider = row.find("provider");
      const Json* id = row.find("id");
      if (is_default == nullptr || !is_default->is_bool() ||
          !is_default->as_bool() || provider == nullptr ||
          !provider->is_string() || id == nullptr || !id->is_string()) {
        continue;
      }
      if (trim_whitespace(provider->as_string()).empty() ||
          trim_whitespace(id->as_string()).empty()) {
        continue;
      }
      return SavedRoute{provider->as_string(), id->as_string()};
    }
    return std::nullopt;
  } catch (...) {
    return std::nullopt;
  }
}

void ClientState::set_request_timeout(std::optional<double> timeout_seconds) {
  std::lock_guard<std::mutex> lock(timeout_mutex);
  request_timeout_seconds = timeout_seconds;
}

std::optional<double> ClientState::current_request_timeout() const {
  std::lock_guard<std::mutex> lock(timeout_mutex);
  return request_timeout_seconds;
}

std::size_t ClientState::pending_request_count() const {
  std::lock_guard<std::mutex> lock(mutex);
  return responses.size();
}

std::size_t ClientState::active_subscription_count() const {
  std::lock_guard<std::mutex> lock(mutex);
  return subscribers.size();
}

std::size_t ClientState::pending_notification_count() const {
  return notifications.size();
}

long ClientState::process_id() const {
  const auto handle = process.load();
  return handle == nullptr ? 0 : static_cast<long>(handle->pid);
}

bool ClientState::is_running() const {
  const auto handle = process.load();
  return handle != nullptr && handle->pid > 0 && !handle->poll().has_value();
}

}  // namespace detail

// ---------------------------------------------------------------------------
// NotificationSubscription
// ---------------------------------------------------------------------------

NotificationSubscription::NotificationSubscription(
    std::shared_ptr<detail::ClientState> state, std::string subscription_id,
    std::shared_ptr<detail::NotificationQueue> notifications)
    : state_(std::move(state)),
      subscription_id_(std::move(subscription_id)),
      notifications_(std::move(notifications)) {}

NotificationSubscription::NotificationSubscription(
    NotificationSubscription&& other) noexcept
    : state_(std::move(other.state_)),
      subscription_id_(std::move(other.subscription_id_)),
      notifications_(std::move(other.notifications_)),
      closed_(other.closed_.exchange(true)) {}

NotificationSubscription& NotificationSubscription::operator=(
    NotificationSubscription&& other) noexcept {
  if (this != &other) {
    close();
    state_ = std::move(other.state_);
    subscription_id_ = std::move(other.subscription_id_);
    notifications_ = std::move(other.notifications_);
    closed_.store(other.closed_.exchange(true));
  }
  return *this;
}

NotificationSubscription::~NotificationSubscription() { close(); }

Notification NotificationSubscription::next(
    std::optional<double> timeout_seconds) {
  if (!notifications_) {
    throw TransportClosedError("subscription is not active");
  }
  auto item = notifications_->items.pop_for(timeout_seconds);
  if (!item.has_value()) {
    throw TimeoutError("timed out waiting for an SDK notification");
  }
  return std::move(*item);
}

void NotificationSubscription::drain(
    const NotificationCallback& on_notification) {
  if (!notifications_) return;
  while (true) {
    auto item = notifications_->items.pop_nowait();
    if (!item.has_value()) return;
    on_notification(*item);
  }
}

void NotificationSubscription::close() noexcept {
  if (closed_.exchange(true)) return;
  if (state_ != nullptr && !subscription_id_.empty()) {
    try {
      state_->unsubscribe(subscription_id_);
    } catch (...) {
    }
  }
}

// ---------------------------------------------------------------------------
// HarnessClient
// ---------------------------------------------------------------------------

HarnessClient::HarnessClient(
    HarnessConfig config,
    std::optional<std::vector<std::string>> launch_args)
    : state_(std::make_shared<detail::ClientState>(
          std::move(config), std::move(launch_args))) {}

HarnessClient::~HarnessClient() { close(); }

const HarnessConfig& HarnessClient::config() const noexcept {
  return state_->config;
}

void HarnessClient::start() { state_->start(); }

void HarnessClient::close() noexcept { state_->close(); }

InitializeResponse HarnessClient::initialize(
    const InitializeOptions& options) {
  return state_->initialize(options);
}

std::string HarnessClient::session_prompt(
    const std::string& session_id,
    const std::vector<JsonObject>& content_blocks,
    const PromptOptions& options) {
  return state_->session_prompt(session_id, content_blocks, options);
}

void HarnessClient::resume_session(
    const std::string& session_id,
    std::optional<ResumeSessionOptions> options) {
  state_->resume_session(session_id, std::move(options));
}

QueryResponse HarnessClient::session_query(
    const std::string& session_id, const std::string& input,
    const std::optional<std::string>& time_zone) {
  Json::Object block;
  block.emplace_back("type", Json::string("text"));
  block.emplace_back("text", Json::string(input));
  return state_->session_query(session_id, {Json::object(std::move(block))},
                               time_zone);
}

QueryResponse HarnessClient::session_query(
    const std::string& session_id,
    const std::vector<JsonObject>& content_blocks,
    const std::optional<std::string>& time_zone) {
  return state_->session_query(session_id, content_blocks, time_zone);
}

std::string HarnessClient::get_working_directory(
    const std::string& session_id) {
  return state_->get_working_directory(session_id);
}

std::string HarnessClient::set_working_directory(
    const std::string& session_id, const std::string& path) {
  return state_->set_working_directory(session_id, path);
}

JsonValue HarnessClient::request(
    const std::string& method, const JsonValue& params,
    const RequestOptions& options) {
  return state_->request(method, params, options);
}

void HarnessClient::notify(
    const std::string& method, const JsonValue& params) {
  state_->notify(method, params);
}

Notification HarnessClient::next_notification() {
  return state_->notifications.pop();
}

NotificationSubscription HarnessClient::subscribe_notifications(
    NotificationFilter notification_filter) {
  return state_->subscribe_notifications(std::move(notification_filter));
}

NotificationSubscription HarnessClient::subscribe_session_notifications(
    const std::string& session_id) {
  return state_->subscribe_session_notifications(session_id);
}

IncomingRequest HarnessClient::next_request() {
  return state_->requests.pop();
}

void HarnessClient::respond(
    const JsonValue& request_id, const JsonValue& result) {
  state_->respond(request_id, result);
}

void HarnessClient::respond_error(
    const JsonValue& request_id, std::int64_t code,
    const std::string& message, const JsonValue& data) {
  state_->respond_error(request_id, code, message, data);
}

std::optional<SavedRoute> HarnessClient::saved_route(
    double timeout_seconds) {
  return state_->saved_route(timeout_seconds);
}

void HarnessClient::set_request_timeout(std::optional<double> timeout_seconds) {
  state_->set_request_timeout(timeout_seconds);
}

std::size_t HarnessClient::pending_request_count() const {
  return state_->pending_request_count();
}

std::size_t HarnessClient::active_subscription_count() const {
  return state_->active_subscription_count();
}

std::size_t HarnessClient::pending_notification_count() const {
  return state_->pending_notification_count();
}

long HarnessClient::process_id() const { return state_->process_id(); }

bool HarnessClient::is_running() const { return state_->is_running(); }

}  // namespace oh_my_agent_sdk::runtime
