// Drives Chromium from C++, with no Node and no Playwright: the DevTools protocol over --remote-debugging-pipe (fds 3 and 4,
// NUL-separated JSON), read with the engine's own JSON reader. Two modes:
//   driver page <url | site directory>     the page test: meaning explained, every component shown live by the engine
//                                           (the worked example's program read back in every part, the file taken apart,
//                                           the sentences, a conflict, the reads, text and FineWeb-Edu streamed in), then
//                                           the same program in a second browser
//   driver run <directory> <query> [--digests file]
//                                           opens <directory>/run.html?<query> (a wasm build of a C++ suite, see build.sh),
//                                           prints its console until it reports "# exit N", exits N; with --digests, every
//                                           "# ... digest: ..." line of the native run in that file must be printed the same
// A directory is served on a loopback port with Cross-Origin-Opener-Policy and -Embedder-Policy, so the threaded build runs
// (MEANING_DRIVER_PLAIN=1: without them, as GitHub Pages serves the site).
// Chromium: $CHROME, else Playwright's under /opt/pw-browsers, else google-chrome / chromium on PATH.
#include "../src/meaning.cpp"
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <glob.h>
#include <netinet/in.h>
#include <poll.h>
#include <regex>
#include <signal.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
typedef std::chrono::steady_clock Clock;
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
[[noreturn]] void fail(const std::string& what) { throw Failure(what); }
bool has_prefix(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
std::string brief(const std::string& s, size_t n = 400) { return s.size() > n ? s.substr(0, n) + "..." : s; }

// ---- base64 (CDP carries bodies so) ----
const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64enc(const std::string& in) {
  std::string o;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    unsigned v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
    o += B64[v >> 18]; o += B64[v >> 12 & 63]; o += B64[v >> 6 & 63]; o += B64[v & 63];
  }
  if (i < in.size()) {
    unsigned v = (unsigned char)in[i] << 16 | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0);
    o += B64[v >> 18]; o += B64[v >> 12 & 63]; o += i + 1 < in.size() ? B64[v >> 6 & 63] : '='; o += '=';
  }
  return o;
}
std::string b64dec(const std::string& in) {
  std::string o; unsigned v = 0; int n = 0;
  for (char c : in) {
    const char* p = strchr(B64, c);
    if (!p || !c) continue;
    v = v << 6 | (unsigned)(p - B64);
    if ((n += 6) >= 8) { n -= 8; o += (char)(v >> n & 255); }
  }
  return o;
}

// ---- a static server for a site directory ----
struct Server {
  std::string root;
  int fd = -1, port = 0;
  std::thread th;
  std::atomic<bool> stop{false};
  static const char* type(const std::string& f) {
    static const std::pair<const char*, const char*> T[] = {{".html", "text/html; charset=utf-8"}, {".js", "text/javascript"}, {".mjs", "text/javascript"},
      {".wasm", "application/wasm"}, {".json", "application/json"}, {".css", "text/css"}, {".txt", "text/plain; charset=utf-8"}};
    for (auto& t : T) { size_t n = strlen(t.first); if (f.size() >= n && f.compare(f.size() - n, n, t.first) == 0) return t.second; }
    return "application/octet-stream";
  }
  static void reply(int c, const std::string& root) {
    std::string req; char b[8192];
    while (req.find("\r\n\r\n") == std::string::npos) { ssize_t k = recv(c, b, sizeof b, 0); if (k <= 0) break; req.append(b, (size_t)k); }
    std::string path = req.substr(0, req.find("\r\n"));
    size_t a = path.find(' '), z = path.rfind(' ');
    path = a != std::string::npos && z > a ? path.substr(a + 1, z - a - 1) : "/";
    path = path.substr(0, path.find_first_of("?#"));
    std::string dec;  // percent-decoding
    for (size_t i = 0; i < path.size(); i++)
      if (path[i] == '%' && i + 2 < path.size()) { dec += (char)strtol(path.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; } else dec += path[i];
    std::string file = root + dec, body, head;
    struct stat st;
    if (dec.find("..") == std::string::npos && stat(file.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) file += (file.back() == '/' ? "" : "/") + std::string("index.html");
    FILE* f = dec.find("..") == std::string::npos ? fopen(file.c_str(), "rb") : nullptr;
    if (f) { size_t k; while ((k = fread(b, 1, sizeof b, f)) > 0) body.append(b, k); fclose(f); }
    if (f) head = "HTTP/1.1 200 OK\r\nContent-Type: " + std::string(type(file)) + "\r\n";
    else head = "HTTP/1.1 404 Not Found\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n";
    // MEANING_DRIVER_PLAIN=1 serves like GitHub Pages, without these headers (coi.js then isolates the page with its worker).
    if (!getenv("MEANING_DRIVER_PLAIN")) head += "Cross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp\r\nCross-Origin-Resource-Policy: same-origin\r\n";
    head += "\r\n";
    std::string all = head + body;
    for (size_t sent = 0; sent < all.size();) { ssize_t k = send(c, all.data() + sent, all.size() - sent, MSG_NOSIGNAL); if (k <= 0) break; sent += (size_t)k; }
    close(c);
  }
  void start(const std::string& dir) {
    root = dir;
    while (root.size() > 1 && root.back() == '/') root.pop_back();
    fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = 0;
    socklen_t len = sizeof addr;
    if (bind(fd, (sockaddr*)&addr, sizeof addr) < 0 || listen(fd, 64) < 0 || getsockname(fd, (sockaddr*)&addr, &len) < 0) fail("cannot serve " + dir);
    port = ntohs(addr.sin_port);
    th = std::thread([this] {
      while (!stop) {
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        int c = accept(fd, nullptr, nullptr);
        if (c >= 0) std::thread(reply, c, root).detach();
      }
    });
  }
  std::string url() const { return "http://127.0.0.1:" + std::to_string(port) + "/"; }
  ~Server() { stop = true; if (th.joinable()) th.join(); if (fd >= 0) close(fd); }
};

// ---- Chromium over the DevTools pipe ----
std::string find_chrome() {
  if (const char* c = getenv("CHROME")) return c;
  glob_t g;
  std::string found;
  for (const char* pat : {"/opt/pw-browsers/chromium-*/chrome-linux*/chrome", "/opt/pw-browsers/chromium"})
    if (found.empty() && glob(pat, 0, nullptr, &g) == 0) { if (g.gl_pathc) found = g.gl_pathv[g.gl_pathc - 1]; globfree(&g); }
  struct stat st;
  if (!found.empty() && stat(found.c_str(), &st) == 0 && S_ISREG(st.st_mode)) return found;
  for (const char* n : {"google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "chrome"}) {
    const char* path = getenv("PATH");
    std::string p = path ? path : "/usr/bin";
    for (size_t a = 0; a <= p.size();) {
      size_t b = p.find(':', a); if (b == std::string::npos) b = p.size();
      std::string f = p.substr(a, b - a) + "/" + n;
      if (access(f.c_str(), X_OK) == 0) return f;
      a = b + 1;
    }
  }
  fail("no Chromium found: set CHROME");
}

struct Browser {
  pid_t pid = -1;
  int wfd = -1, rfd = -1, next = 1;
  std::string buf, profile;
  std::vector<std::string> errors, console;
  std::function<void(const J&)> on_event;  // also called for every event (after the built-in handling)
  bool echo = false;                       // print console lines as they come
  bool webgpu = false;                     // launch with WebGPU (SwiftShader where there is no GPU) instead of --disable-gpu

  void launch() {
    const std::string chrome = find_chrome();
    char tmpl[] = "/tmp/meaning-driver-XXXXXX";
    profile = mkdtemp(tmpl) ? tmpl : "/tmp/meaning-driver";
    int in[2], out[2];  // in: we write, Chromium reads fd 3; out: Chromium writes fd 4
    if (pipe(in) < 0 || pipe(out) < 0) fail("pipe");
    pid = fork();
    if (pid == 0) {
      int r = fcntl(in[0], F_DUPFD, 10), w = fcntl(out[1], F_DUPFD, 10);
      dup2(r, 3); dup2(w, 4);
      for (int fd = 5; fd < 1024; fd++) close(fd);
      if (!getenv("MEANING_DRIVER_LOG")) { int nul = open("/dev/null", O_WRONLY); dup2(nul, 1); dup2(nul, 2); }
      const std::string user = "--user-data-dir=" + profile;
      const char* gpu = webgpu ? "--enable-unsafe-webgpu" : "--disable-gpu";
      execl(chrome.c_str(), chrome.c_str(), "--headless=new", "--no-sandbox", "--remote-debugging-pipe", user.c_str(), "--no-first-run",
            "--no-default-browser-check", gpu, "--disable-dev-shm-usage", "--disable-extensions", "--mute-audio", "about:blank", (char*)nullptr);
      _exit(127);
    }
    close(in[0]); close(out[1]);
    wfd = in[1]; rfd = out[0];
    signal(SIGPIPE, SIG_IGN);
  }
  ~Browser() {
    if (pid > 0) {
      if (wfd >= 0) { send("Browser.close", "{}"); close(wfd); }
      for (int i = 0; i < 50 && waitpid(pid, nullptr, WNOHANG) == 0; i++) usleep(100000);
      if (waitpid(pid, nullptr, WNOHANG) == 0) { kill(pid, SIGKILL); waitpid(pid, nullptr, 0); }
    }
    if (rfd >= 0) close(rfd);
    if (!profile.empty()) { std::string cmd = "rm -rf '" + profile + "'"; if (system(cmd.c_str()) != 0) {} }
  }
  int send(const std::string& method, const std::string& params, const std::string& session = "") {
    const int id = next++;
    std::string m = "{\"id\":" + std::to_string(id) + ",\"method\":" + jquote(method) + ",\"params\":" + params + (session.empty() ? "" : ",\"sessionId\":" + jquote(session)) + "}";
    m += '\0';
    for (size_t sent = 0; sent < m.size();) { ssize_t k = write(wfd, m.data() + sent, m.size() - sent); if (k <= 0) fail("Chromium closed its pipe"); sent += (size_t)k; }
    return id;
  }
  void event(const J& m) {
    const std::string& method = m.at("method").s;
    const J& p = m.at("params");
    if (method == "Runtime.exceptionThrown") {
      const J& d = p.at("exceptionDetails");
      const std::string desc = d.at("exception").at("description").s;
      errors.push_back(desc.empty() ? d.at("text").s : desc);
    } else if (method == "Runtime.consoleAPICalled") {
      std::string line;
      for (auto& a : p.at("args").a) {
        const J& v = a.at("value");
        line += (line.empty() ? "" : " ") + (v.t == 's' ? v.s : v.t == 'n' ? a.at("description").s : jstr(v));
      }
      if (p.at("type").s == "error" || p.at("type").s == "warning") line = "[" + p.at("type").s + "] " + line;
      console.push_back(line);
      if (echo) { printf("%s\n", line.c_str()); fflush(stdout); }
    }
    if (on_event) on_event(m);
  }
  // Reads messages for up to `ms` (or until one arrives with id `want`, which is returned).
  J pump(int ms, int want = 0) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
      size_t z;
      while ((z = buf.find('\0')) != std::string::npos) {
        std::string one = buf.substr(0, z);
        buf.erase(0, z + 1);
        Parser p(one);
        J m = p.all();
        if (m.at("id").t == 'd') { if (want && (int)m.at("id").d == want) return m; continue; }
        if (m.at("method").t == 's') event(m);
      }
      const int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
      if (left <= 0) return J();
      pollfd pf{rfd, POLLIN, 0};
      if (poll(&pf, 1, left) <= 0) continue;
      char b[1 << 16];
      ssize_t k = read(rfd, b, sizeof b);
      if (k <= 0) fail("Chromium exited");
      buf.append(b, (size_t)k);
    }
  }
  J call(const std::string& method, const std::string& params = "{}", const std::string& session = "", int ms = 60000) {
    const int id = send(method, params, session);
    J r = pump(ms, id);
    if (r.t == 'n') fail(method + ": no answer in " + std::to_string(ms / 1000) + " s");
    if (r.at("error").t == 'o') fail(method + ": " + r.at("error").at("message").s);
    return r.at("result");
  }
};

// Helpers the page test calls in the page (installed in every document before its own scripts).
const char* HELPERS = R"JS(
window.__d = {
  q(sel) { const e = document.querySelector(sel); if (!e) throw new Error('no element ' + sel); return e; },
  ready(sel) { const e = document.querySelector(sel); return !!e && !e.disabled; },
  text(sel) { return this.q(sel).textContent.replace(/\s+/g, ' '); },
  fire(e) { e.dispatchEvent(new Event('input', { bubbles: true })); e.dispatchEvent(new Event('change', { bubbles: true })); },
  fill(sel, v) { const e = this.q(sel); e.focus(); e.value = v; this.fire(e); return true; },
  select(sel, v) { const e = this.q(sel); if (typeof v === 'number') e.selectedIndex = v; else e.value = v; this.fire(e); return true; },
  check(sel, on) { const e = this.q(sel); if (e.checked !== on) e.click(); return true; },
  // Shows the element as a person would find it: every <details> around it opened, scrolled into view.
  open(sel) { const e = this.q(sel); for (let d = e.closest('details'); d; d = d.parentElement.closest('details')) d.open = true; e.scrollIntoView({ block: 'center' }); return true; },
  shown(sel) { const e = this.q(sel); return !e.closest('[hidden]'); },
};
)JS";

struct Page {
  Browser& b;
  std::string session, target;
  Page(Browser& br) : b(br) {
    target = b.call("Target.createTarget", "{\"url\":\"about:blank\"}").at("targetId").s;
    session = b.call("Target.attachToTarget", "{\"targetId\":" + jquote(target) + ",\"flatten\":true}").at("sessionId").s;
    b.call("Page.enable", "{}", session);
    b.call("Runtime.enable", "{}", session);
    b.call("Page.addScriptToEvaluateOnNewDocument", "{\"source\":" + jquote(HELPERS) + "}", session);
  }
  void close() { b.call("Target.closeTarget", "{\"targetId\":" + jquote(target) + "}"); }
  void go(const std::string& url) {
    bool loaded = false;
    auto prev = b.on_event;
    b.on_event = [&](const J& m) { if (m.at("method").s == "Page.loadEventFired" && m.at("sessionId").s == session) loaded = true; if (prev) prev(m); };
    J r = b.call("Page.navigate", "{\"url\":" + jquote(url) + "}", session);
    if (r.at("errorText").t == 's' && !r.at("errorText").s.empty()) { b.on_event = prev; fail("navigate " + url + ": " + r.at("errorText").s); }
    const auto end = Clock::now() + std::chrono::seconds(60);
    while (!loaded && Clock::now() < end) b.pump(100);
    b.on_event = prev;
    if (!loaded) fail("page did not load: " + url);
  }
  // Evaluates an expression (awaiting a promise) and returns its value; a thrown error is a failure.
  J js(const std::string& expr) {
    J r = b.call("Runtime.evaluate", "{\"expression\":" + jquote(expr) + ",\"awaitPromise\":true,\"returnByValue\":true}", session);
    if (r.at("exceptionDetails").t == 'o') {
      const J& d = r.at("exceptionDetails");
      fail("in page: " + (d.at("exception").at("description").s.empty() ? d.at("text").s : d.at("exception").at("description").s) + "\n  evaluating: " + brief(expr, 200));
    }
    return r.at("result").at("value");
  }
  // Polls a condition until it holds (errors while the page changes count as not yet).
  void wait(const std::string& cond, int ms, const std::string& what) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    std::string last;
    for (;;) {
      try { J v = js("!!(" + cond + ")"); if (v.t == 'b' && v.d) return; } catch (const Failure& f) { last = f.what(); }
      if (Clock::now() > end) fail("timed out waiting for " + what + (last.empty() ? "" : " (" + last + ")"));
      b.pump(100);
    }
  }
  // Waits for the engine to load (the status line says it is ready, or why not). On a timeout it says which document the
  // browser shows instead (its own error page after a failed navigation, a host's error page, or the page stuck loading) and
  // the first page error, as the condition alone cannot.
  // The page marks the body once the engine has loaded (data-engine: ready, or error with the error in #status).
  void wait_engine(const std::string& ready = "/^(ready|error)$/.test(document.body.dataset.engine || '')") {
    try { wait(ready, 60000, "the engine to load"); }
    catch (const Failure& f) {
      std::string shown;
      try { shown = js("location.href + ' | title: ' + document.title + ' | text: ' + (document.body ? document.body.innerText : '').replace(/\\s+/g, ' ').slice(0, 300)").s; }
      catch (const Failure& g) { shown = std::string("unknown (") + g.what() + ")"; }
      fail(std::string(f.what()) + "\n  showing: " + shown + (b.errors.empty() ? "" : "\n  page error: " + b.errors[0]));
    }
  }
  std::string text(const std::string& sel) { return js("__d.text(" + jquote(sel) + ")").s; }
  // Shows the element (its <details> opened, scrolled into view) and waits until nothing hides it.
  void open(const std::string& sel) {
    wait("document.querySelector(" + jquote(sel) + ")", 30000, sel);
    js("__d.open(" + jquote(sel) + ")");
    wait("__d.shown(" + jquote(sel) + ")", 10000, sel + " shown");
  }
  void fill(const std::string& sel, const std::string& v) { open(sel); js("__d.fill(" + jquote(sel) + "," + jquote(v) + ")"); }
  void click(const std::string& sel) { wait("__d.ready(" + jquote(sel) + ")", 30000, sel + " to be enabled"); open(sel); js("__d.q(" + jquote(sel) + ").click()"); }
  void select(const std::string& sel, const std::string& v) { open(sel); js("__d.select(" + jquote(sel) + "," + jquote(v) + ")"); }
  void select_index(const std::string& sel, int i) { open(sel); js("__d.select(" + jquote(sel) + "," + std::to_string(i) + ")"); }
  void check(const std::string& sel, bool on) { open(sel); js("__d.check(" + jquote(sel) + "," + (on ? "true" : "false") + ")"); }
  std::string value(const std::string& sel) { return js("__d.q(" + jquote(sel) + ").value").s; }
  J value_json(const std::string& sel) { std::string v = value(sel); Parser p(v); return p.all(); }
  bool disabled(const std::string& sel) { return js("__d.q(" + jquote(sel) + ").disabled").d != 0; }
  int count(const std::string& sel) { return (int)js("document.querySelectorAll(" + jquote(sel) + ").length").d; }
  // Expects the element's text (whitespace squashed) to contain each string, or match each /regex/; retried for a while, as a
  // panel may still be rendering.
  void expect(const std::string& sel, std::initializer_list<std::string> want) {
    const auto end = Clock::now() + std::chrono::seconds(10);
    for (;;) {
      std::string t, missing;
      try { t = text(sel); } catch (const Failure& f) { t.clear(); missing = f.what(); }
      if (missing.empty())
        for (auto& w : want) {
          const bool re = w.size() > 2 && w.front() == '/' && w.back() == '/';
          const bool hit = re ? std::regex_search(t, std::regex(w.substr(1, w.size() - 2), std::regex::ECMAScript)) : t.find(w) != std::string::npos;
          if (!hit) { missing = w; break; }
        }
      if (missing.empty()) return;
      if (Clock::now() > end) fail(sel + " lacks " + missing + ": " + brief(t));
      b.pump(200);
    }
  }
};

// The FineWeb-Edu documents a site built with the samples serves (./fineweb/ and ./fineweb/large/): the picker lists every one;
// the shortest and the longest are streamed from the network into the branch yours, part by part, and each time the branch's
// program is at most a thousandth of the text it has read, or 4 KiB. A site without them shows no picker
// (MEANING_REQUIRE_FINEWEB=1 fails then). Returns the bytes streamed.
size_t fineweb_test(Page& page) {
  const J small = page.js("fetch('./fineweb/index.json').then(r => r.ok ? r.json() : []).catch(() => [])");
  const J large = page.js("fetch('./fineweb/large/index.json').then(r => r.ok ? r.json() : []).catch(() => [])");
  const size_t n = (small.t == 'a' ? small.a.size() : 0) + (large.t == 'a' ? large.a.size() : 0);
  if (!n) {
    if (const char* req = getenv("MEANING_REQUIRE_FINEWEB"); req && *req == '1') fail("this site has no FineWeb-Edu samples (MEANING_REQUIRE_FINEWEB=1)");
    if (!page.js("document.getElementById('fw').hidden").d) fail("#fw is shown without ./fineweb/index.json");
    printf("# fineweb: no samples in this site, and the page shows no picker\n");
    return 0;
  }
  page.wait("window.__fineweb && !document.getElementById('fw').hidden", 30000, "the FineWeb-Edu picker");
  if ((size_t)page.count("#fwsel option") != n) fail("#fwsel lists " + std::to_string(page.count("#fwsel option")) + " documents, the indexes " + std::to_string(n));
  // the shortest and the longest of every document served
  const J docs = page.js("window.__fineweb.map((d, i) => ({ i, bytes: d.bytes, path: d.path }))");
  size_t lo = 0, hi = 0;
  for (size_t i = 0; i < docs.a.size(); i++) {
    if (docs.a[i].at("bytes").d < docs.a[lo].at("bytes").d) lo = i;
    if (docs.a[i].at("bytes").d > docs.a[hi].at("bytes").d) hi = i;
  }
  size_t total = 0;
  for (const size_t k : {lo, hi}) {
    const J& d = docs.a[k];
    const double before = page.js("window.__try ? window.__try.info.text_bytes : 0").d;
    page.js("window.__try = null; document.getElementById('fwsel').value = '" + std::to_string(k) + "', true");
    const double t0 = page.js("performance.now()").d;
    page.click("#fw-go");
    page.wait("window.__try && window.__try.result", 120000, d.at("path").s + " streamed into the program");
    const double ms = page.js("performance.now()").d - t0;
    const J t = page.js("window.__try");
    const J &p = t.at("info"), &r = t.at("result");
    // the text read is exactly the document's bytes (in UTF-8, as served), and the program keeps to its budget
    const double served = page.js("fetch(" + jquote(d.at("path").s) + ").then(r => r.arrayBuffer()).then(b => b.byteLength)").d;
    if (r.at("bytes").d != served || p.at("text_bytes").d != before + served || p.at("bytes").d > std::max(p.at("text_bytes").d / 1000, 4096.0) || p.at("format").d != 13)
      fail(d.at("path").s + ": " + jstr(t) + " (served " + std::to_string((long long)served) + " B)");
    page.expect("#try-sum", {"budget: max(text / 1000, 4 KiB)", "\xE2\x9C\x93"});
    printf("# fineweb: %s, %.0f B streamed in %.0f part(s) in %.0f ms; the program is %.0f B for %.0f B of text read (%.0f gates, %.0f read off)\n", d.at("path").s.c_str(),
           served, r.at("parts").d, ms, p.at("bytes").d, p.at("text_bytes").d, p.at("facts").d, p.at("derived").d);
    total += (size_t)served;
  }
  printf("# fineweb: %zu documents in the picker; the shortest and the longest streamed into the program\n", n);
  return total;
}

// Nothing sticks out of the page at a phone's width or a desktop's: every element ends inside the window, unless it is inside a
// box that scrolls sideways (a wide table, a drawing, a disassembly). Every link of the contents names a section the page has.
void layout_test(Page& page) {
  page.js("document.querySelectorAll('details').forEach(d => d.open = true), true");
  const J ids = page.js("[...document.querySelectorAll('nav.toc a')].map(a => a.hash.slice(1))");
  if (ids.t != 'a' || ids.a.size() < 12) fail("the contents: " + jstr(ids));
  for (const J& id : ids.a) if (page.count("section#" + id.s) != 1) fail("the contents link #" + id.s + ", which names no section");
  for (const int w : {360, 1280}) {
    page.b.call("Emulation.setDeviceMetricsOverride", "{\"width\":" + std::to_string(w) + ",\"height\":800,\"deviceScaleFactor\":1,\"mobile\":" + (w < 600 ? "true" : "false") + "}", page.session);
    page.b.pump(300);
    const std::string out = page.js(
        "(() => { const W = innerWidth, page = document.documentElement.scrollWidth;"
        " const scrolls = e => { for (let p = e.parentElement; p; p = p.parentElement) if (getComputedStyle(p).overflowX !== 'visible' && p !== document.body && p !== document.documentElement) return true; return false; };"
        " const e = [...document.body.querySelectorAll('*')].find(e => e.getBoundingClientRect().right > W + 1 && !scrolls(e));"
        " return page <= W && !e ? '' : `at ${W} px: the page is ${page} px wide` + (e ? `; <${e.tagName.toLowerCase()}${e.id ? '#' + e.id : ''}> ends at ${Math.round(e.getBoundingClientRect().right)}: ${e.textContent.trim().slice(0, 60)}` : ''); })()").s;
    if (!out.empty()) fail("sticks out " + out);
  }
  page.b.call("Emulation.clearDeviceMetricsOverride", "{}", page.session);
  printf("# layout: %zu sections in the contents; nothing sticks out at 360 or 1280 px\n", ids.a.size());
}

// The page: meaning explained, every component shown live by the engine (index.html). It loads the engine, builds the worked
// example's program in a store of its own and shows each part read back from it: the summary, the wires, the circuit, the gates
// with their versors, what running reads off, the eight geometry rules, both spaces drawn from the spheres the engine built
// (each sphere inside the spheres it lies in, its radius its scope, meet spheres where two concepts meet), the file taken apart byte by byte (header CRC, frame, inflated body, columns, SHA-256), the sentences'
// gates, a conflict, the store's branches and the reads; then text read into a branch of one's own, a document streamed in parts,
// a read stopped part way, a program downloaded and opened (and a changed one refused), and the FineWeb-Edu documents.
// Returns the example program's digest, which a second browser must give the same.
std::string page_test(Browser& br, const std::string& url) {
  Page page(br);
  page.go(url);
  page.wait_engine();
  const std::string status = page.text("#status");
  if (page.js("document.body.dataset.engine").s != "ready") fail("the engine did not load: " + status);
  if (!status.empty()) fail("the header shows a status once the engine is ready: " + status);
  printf("# page: %s, %s\n", url.c_str(), page.js("crossOriginIsolated ? 'cross-origin isolated (threaded build)' : 'not isolated (single-threaded build)'").s.c_str());
  // The header names the commit the page was built from, beside the version. MEANING_EXPECT_BUILD (CI: the commit it built or
  // deployed) must be that commit, so a stale deployment fails here; without it a commit link must still name a full commit.
  {
    const std::string href = page.js("document.getElementById('build').getAttribute('href') || ''").s, shown = page.text("#build");
    if (const char* want = getenv("MEANING_EXPECT_BUILD"); want && *want) {
      const std::string w = want;
      const std::string tail = "/commit/" + w;
      if (w.size() != 40 || href.size() < tail.size() || href.compare(href.size() - tail.size(), tail.size(), tail) != 0 ||
          shown != "commit " + w.substr(0, 7) || page.js("document.getElementById('build').hidden ? 1 : 0").d != 0)
        fail("the header shows \"" + shown + "\" (" + href + "), expected commit " + w);
      printf("# page build: %s\n", w.substr(0, 7).c_str());
    } else if (!href.empty() && !std::regex_search(href, std::regex("^https://github\\.com/svr-net/meaning/commit/[0-9a-f]{40}$"))) {
      fail("#build does not link a commit: " + href);
    }
  }
  // The header links the page that shows what the 1 GiB program answers about its names.
  {
    const std::string says = page.js("(document.querySelector('#says-link a') || {}).href || ''").s;
    if (says != "https://claude.ai/artifact/PWkyyCinghhsMzz6WVGy53") fail("the header does not link what the program says: " + says);
  }
  // The release and the program's format, from the engine.
  page.expect("#version", {"/^v\\d+\\.\\d+\\.\\d+$/"});
  page.expect("footer", {"meaning program format 13"});
  page.expect("#fmt", {"13"});

  // The worked example: its program, from the engine, read back in every part.
  page.wait("window.__example && window.__file", 60000, "the worked example's program");
  const J ex = page.js("window.__example");
  const J& p = ex.at("info");
  if (p.at("format").d != 13 || p.at("text_bytes").d != ex.at("text_bytes").d || ex.at("text_bytes").d != 454 || p.at("bytes").d > 4096 || !p.at("complete").d ||
      p.at("relation_gates").d < 14 || p.at("derived").d < 12 || p.at("conformal_failed").d != 0 || p.at("conformal_tests").d < 1 || p.at("conflicts").d != 0 ||
      p.at("previous").s != std::string(64, '0') || p.at("geometry").d != 8)
    fail("the example's program: " + jstr(p));
  page.expect("#ex-sum", {"format 13", "gates stored", "facts derived: ", "read off their conformal geometry", "0 failed", "no gate read was left out"});
  page.expect("#ex-wires", {"e0", "dog a kind", "poodle a kind", "Paris an individual", "Marie Curie", "a label"});
  page.expect("#ex-gates", {"GATE f", "poodle is_a dog", "Paris capital_of France", "KIND sphere s", "D(1/3)", "meet sphere s", "PLACE point: T(", "whale not is_a fish", "may", "CIRCUIT f"});
  page.expect("#ex-holds", {"HOLDS f", "poodle is_a animal", "poodle is_a pet", "dog is_a animal", "Marie Curie born_in Europe", "Montmartre located_in Western Europe", "Montmartre located_in Europe"});
  page.expect("#run-chains", {"poodle is_a animal", "via poodle is_a dog \xC2\xB7 dog is_a mammal \xC2\xB7 mammal is_a animal", "Marie Curie born_in Europe"});
  if (page.count("#ex-circuit svg > g") != (int)p.at("relation_gates").d) fail("#ex-circuit draws " + std::to_string(page.count("#ex-circuit svg > g")) + " gates, the program has " + jstr(p.at("relation_gates")));
  {
    const double lines = page.js("document.getElementById('ex-disasm').textContent.split('\\n').filter(l => /^GATE |^CIRCUIT /.test(l)).length").d;
    const double holds = page.js("document.getElementById('ex-disasm').textContent.split('\\n').filter(l => /^(HOLDS|SOME) /.test(l)).length").d;
    if (lines != p.at("facts").d || holds != p.at("derived").d) fail("#ex-disasm: " + std::to_string(lines) + " gates and " + std::to_string(holds) + " derived, the program " + jstr(p));
  }
  // The geometry: the eight rules as the program prints them, and both spaces drawn from the spheres the engine built (SPHERE,
  // MEET and POINT lines). Every thing has one sphere of its own; dog lies in pet and in mammal, which lie in neither, so the two
  // overlap: a lens of dashed meet spheres around dog's, crossing; likewise France in Europe and Western Europe. Each drawn
  // sphere lies inside a sphere of what it lies in, as the program's containment test says, and its radius is its scope
  // (poodle 2, dog 6).
  page.expect("#geo-rules", {"GEOMETRY g0 located_in(x,y) in PLACE", "GEOMETRY g3 born_in(x,y)", "GEOMETRY g7 is_a(x,y) in KIND"});
  if (page.count("#geo-rules b") != 8) fail("#geo-rules: " + std::to_string(page.count("#geo-rules b")) + " rules");
  const std::string balls = "(sel, name) => [...document.querySelectorAll(sel + ' circle[data-name=\"' + name + '\"]')].map(c => ({ x: +c.getAttribute('cx'), y: +c.getAttribute('cy'), r: +c.getAttribute('r'), point: c.hasAttribute('data-point'), meet: c.hasAttribute('data-meet'), radius: +c.getAttribute('data-radius') }))";
  const std::string own = "(sel, name) => (" + balls + ")(sel, name).filter(c => !c.meet)";
  for (auto& [sel, name, k] : std::vector<std::tuple<std::string, std::string, int>>{{"#geo-kind", "poodle", 1}, {"#geo-kind", "dog", 1}, {"#geo-kind", "animal", 1}, {"#geo-kind", "pet", 1},
                                                                                    {"#geo-place", "Montmartre", 1}, {"#geo-place", "France", 1}, {"#geo-place", "Marie Curie", 1}})
    if (page.js("(" + own + ")(" + jquote(sel) + ", " + jquote(name) + ").length").d != k) fail(sel + " draws " + name + " " + jstr(page.js("(" + balls + ")(" + jquote(sel) + ", " + jquote(name) + ")")) + ", not " + std::to_string(k) + " time(s)");
  if (page.js("(" + own + ")('#geo-kind', 'poodle')[0].radius").d != 2 || page.js("(" + own + ")('#geo-kind', 'dog')[0].radius").d != 6)
    fail("radius by scope: poodle " + jstr(page.js("(" + balls + ")('#geo-kind', 'poodle')")) + ", dog " + jstr(page.js("(" + balls + ")('#geo-kind', 'dog')")));
  if (page.count("#geo-kind circle[data-meet]") < 1 || page.count("#geo-place circle[data-meet]") < 1)
    fail("meet spheres drawn: " + std::to_string(page.count("#geo-kind circle[data-meet]")) + " in KIND, " + std::to_string(page.count("#geo-place circle[data-meet]")) + " in PLACE");
  for (auto& [sel, in, out] : std::vector<std::tuple<std::string, std::string, std::string>>{{"#geo-kind", "poodle", "dog"}, {"#geo-kind", "dog", "mammal"}, {"#geo-kind", "mammal", "animal"},
                                                                                            {"#geo-kind", "dog", "pet"}, {"#geo-place", "Montmartre", "Paris"}, {"#geo-place", "Paris", "France"},
                                                                                            {"#geo-place", "Marie Curie", "Warsaw"}, {"#geo-place", "Warsaw", "Poland"}, {"#geo-place", "Poland", "Europe"}})
    // A sphere 2ρ from its container's centre touches it from inside (2ρ + ρ = 3ρ), and the page writes centres and radii to
    // 0.01 of a pixel: two centres and two radii, each off by at most 0.005, can make a touching sphere look 0.025 too far out.
    if (!page.js("((f) => { const a = f(" + jquote(sel) + ", " + jquote(in) + "), b = f(" + jquote(sel) + ", " + jquote(out) + "); return a.length > 0 && a.some(x => b.some(y => Math.hypot(x.x - y.x, x.y - y.y) + x.r <= y.r + 0.025)); })(" + balls + ")").d)
      fail(sel + ": no drawn sphere of " + in + " lies inside one of " + out);
  // Dog's lens, as drawn: the meet spheres of pet and mammal around dog cross (some pets are mammals), and so do pet's and
  // animal's; mammal's lies in animal's (every mammal is an animal); each tooltip names what its meet sphere crosses, from the
  // engine's exact offsets and radii.
  {
    const std::string lens = "((sel, around) => [...document.querySelectorAll(sel + ' circle[data-meet][data-around=\"' + around + '\"]')].map(c => ({ name: c.getAttribute('data-name'), x: +c.getAttribute('cx'), y: +c.getAttribute('cy'), r: +c.getAttribute('r') })))";
    const J got = page.js("((L) => { const by = n => L.find(c => c.name === n), d = (a, b) => Math.hypot(a.x - b.x, a.y - b.y), cross = (a, b) => d(a, b) > Math.abs(a.r - b.r) && d(a, b) < a.r + b.r;"
                          " const p = by('pet'), m = by('mammal'), a = by('animal'); if (!p || !m || !a) return 'missing: ' + JSON.stringify(L);"
                          " if (!cross(p, m)) return 'pet and mammal do not cross'; if (!cross(p, a)) return 'pet and animal do not cross';"
                          " if (!(d(m, a) + m.r <= a.r + 0.025)) return 'mammal does not lie in animal'; return 'ok'; })(" + lens + "('#geo-kind', 'dog'))");
    if (got.s != "ok") fail("#geo-kind, dog's lens: " + jstr(got));
  }
  page.expect("#geo-kind", {"mammal where it holds dog, crossing pet", "pet where it holds dog, crossing"});
  page.expect("#geo-live", {"spheres of its own", "meet spheres in", "lenses", "pairs cross", "0 neither as they should", "points", "the largest radius", "conformal inner products, 0 failed"});
  page.expect("#hero-kind", {"poodle", "animal"});
  page.expect("#wires-live", {"wires", "kinds"});
  page.expect("#gates-live", {"relation gates", "hedged", "negated", "typed gates"});

  // The file, taken apart in the page: what the store exports is the program the store described, its CRC-32 and SHA-256 hold,
  // its payload inflates to the body's length, the totals are the program's, and the eight columns end the body exactly.
  {
    const J f = page.js("window.__file");
    if (f.at("magic").s != "SYNP" || f.at("format").d != 13 || f.at("profile").d != 3 || !f.at("crc_ok").d || !f.at("digest_ok").d || !f.at("body_ok").d || !f.at("body_end_ok").d ||
        f.at("size").d != p.at("bytes").d || f.at("digest").s != p.at("digest").s || f.at("previous").s != p.at("previous").s || f.at("signed").d || f.at("columns").a.size() != 8)
      fail("the file: " + jstr(f));
    const J& t = f.at("totals");
    if (t.a[0].d != p.at("text_bytes").d || t.a[1].d != p.at("documents").d || t.a[3].d != p.at("statements").d || t.a[8].d != p.at("relation_gates").d ||
        t.a[9].d != p.at("typed_gates").d || t.a[10].d != p.at("names").d || f.at("names").a.size() != p.at("names").d)
      fail("the file's totals are not the program's: " + jstr(t) + " | " + jstr(p));
    std::string cols;
    for (auto& c : f.at("columns").a) cols += c.at("name").s + " ";
    if (cols != "names types facts wit versions docs circuit geometry ") fail("the columns: " + cols);
    page.expect("#file-frame", {"\"SYNP\" 13 profile 3", "CRC-32", "\xE2\x9C\x93", "inflated here to", "recomputed here", "not signed"});
    page.expect("#file-hex", {"53 59 4e 50 0d 03"});
    // The names column, back-coded (each name the bytes it shares at its end with the one before, then what it adds), decoded
    // in the page to the names the program's disassembly lists, in the same order: kinds first, each after the names it ends with.
    {
      const J same = page.js("(() => { const dis = window.__example.disasm.split('\\n').map(l => /^(?:WIRE e|NAME n)(\\d+) (\"(?:[^\"\\\\]|\\\\.)*\") /.exec(l)).filter(Boolean).map(m => JSON.parse(m[2]));"
                             " const f = window.__file.names; return dis.length === f.length && dis.every((x, i) => x === f[i]) ? 'ok' : JSON.stringify({ dis, f }); })()");
      if (same.s != "ok") fail("the names column, decoded: " + jstr(same));
    }
    page.expect("#file-body", {"text bytes read", "previous", "names", "circuit", "geometry", "the body ends exactly after the last column"});
    if (page.count("#file-cols tr") != 8) fail("#file-cols: " + std::to_string(page.count("#file-cols tr")) + " rows");
    printf("# example: %.0f B of text, a %.0f-byte program: %.0f relation and %.0f typed gates, %.0f read off in %.0f inner products; the file's CRC, SHA-256, body and 8 columns check in the page\n",
           p.at("text_bytes").d, p.at("bytes").d, p.at("relation_gates").d, p.at("typed_gates").d, p.at("derived").d, p.at("conformal_tests").d);
  }

  // What a sentence gives: each put alone into a branch, its gates read back. A figure of speech, a sentence about an unnamed
  // thing or about some of a kind gives none.
  page.wait("window.__sents && window.__done", 120000, "every sentence read");
  {
    const J s = page.js("window.__sents");
    auto gates = [&](const std::string& sentence) {
      for (auto& r : s.a) if (r.at("s").s == sentence) { std::string g; for (auto& x : r.at("gates").a) g += (g.empty() ? "" : "; ") + x.s; return g; }
      fail("no row for " + sentence);
    };
    for (auto& [sentence, want] : std::vector<std::pair<std::string, std::string>>{
             {"A dog is an animal.", "dog is_a animal"}, {"Dogs are mammals.", "dog is_a mammal"}, {"Mumbai is the largest city in India.", "Mumbai is_a city; Mumbai located_in India"},
             {"Paris is the capital of France.", "Paris capital_of France"}, {"The Eiffel Tower was designed by Gustave Eiffel.", "Gustave Eiffel designed Eiffel Tower"},
             {"Whales are classified as mammals.", "whale is_a mammal"}, {"Whales may be the largest animals.", "whale is_a animal (may)"},
             {"A tomato is not a vegetable but a fruit.", "tomato not is_a vegetable"}, {"Pneumonia is not a single disease.", ""}, {"The city was an important trading centre.", ""},
             {"Large dogs are animals.", ""}, {"Pasteur's father was a tanner.", ""}, {"Knowledge is power.", ""}, {"A school, he argued, was a civilization in microcosm.", ""},
             {"Cities are essentially voids.", ""}, {"A habit is a second nature.", ""}, {"Twigs are used as toothbrushes.", ""}, {"A civilization will be a culture in the end.", ""},
             // 3.9: lists (each item among the kind, never is_a), a sentence's parts at ";", a connective stepped over, and no list of a slot
             {"Cities such as Paris and Lyon are old.", "Lyon member_of city; Paris member_of city"},
             {"Cereals, including wheat and maize, are grasses.", "cereal is_a grass; maize member_of cereal; wheat member_of cereal"},
             {"Marie Curie was born in Warsaw; she discovered polonium.", "Marie Curie born_in Warsaw; Marie Curie discovered polonium"},
             {"However, a tomato is a fruit.", "tomato is_a fruit"}, {"Things such as forks and knives were found.", ""}})
      if (gates(sentence) != want) fail("\"" + sentence + "\" gives \"" + gates(sentence) + "\", expected \"" + want + "\"");
    if (s.a.size() != (size_t)page.count("#sents tr")) fail("#sents: " + std::to_string(page.count("#sents tr")) + " rows for " + std::to_string(s.a.size()) + " sentences");
    printf("# sentences: %zu read alone, each gives the gates expected (figures, unnamed things and some of a kind none)\n", s.a.size());
  }
  // Read one sentence yourself: a chain read off in the lab branch.
  page.fill("#lab-in", "A penguin is a bird. Birds are animals.");
  page.js("window.__lab = null, true");
  page.click("#lab-run");
  page.wait("window.__lab", 30000, "the lab's sentence read");
  {
    const J l = page.js("window.__lab");
    std::string g, h;
    for (auto& x : l.at("gates").a) g += x.s + ";";
    for (auto& x : l.at("holds").a) h += x.s + ";";
    if (g.find("penguin is_a bird;") == std::string::npos || g.find("bird is_a animal;") == std::string::npos || h != "penguin is_a animal;") fail("the lab: " + jstr(l));
  }
  page.expect("#lab-out", {"GATE f", "penguin is_a bird", "HOLDS f", "penguin is_a animal"});
  // A conflict: the denial the geometry contradicts, reported.
  {
    const J c = page.js("window.__conflict");
    if (c.at("conflicts").a.size() != 1 || c.at("conflicts").a[0].at("a").s != "whale not is_a animal" || c.at("conflicts").a[0].at("b").s != "whale is_a animal") fail("the conflict: " + jstr(c));
    page.expect("#conf-out", {"whale not is_a animal", "HOLDS f", "CONFLICT f"});
  }
  // Overlap, read by the synaptic walk: "hunting dog" lies in "dog" by its name; what the page states of dog (a mammal, a pet)
  // is not carried on to it. "A beagle is a dog" is stored (dog lies in what is stated of it), so a beagle lies in mammal, pet
  // and animal, and dog in animal, read off the geometry, each at its geodesic distance. "Dogs eat meat" with "a dog is a pet"
  // holds of some pets and some mammals; dog in mammal and in pet, their meet spheres crossing, gives some pets mammals and
  // some mammals pets (a beagle, a hunting dog and a dog, gives nothing of some: the names hold every hunting dog a dog). "Pets
  // do not eat meat" denies what some pets do: a conflict. The worked example's crossing meet spheres print their rims.
  {
    const J o = page.js("window.__overlap");
    const J& h = o.at("info").at("derived_how");
    std::set<std::string> named_s, some_s, geo_s;
    for (auto& x : o.at("holds").a) (x.at("byName").d ? named_s : x.at("some").d ? some_s : geo_s).insert(x.at("stmt").s);
    auto join = [](const std::set<std::string>& v) { std::string r; for (auto& x : v) r += x + ";"; return r; };
    const std::string named = join(named_s), some = join(some_s), geo = join(geo_s);
    // the denial set against what some of a concept does and against the gate of a thing in it (a dog is a pet)
    std::set<std::string> ovc;
    for (auto& c : o.at("conflicts").a) ovc.insert(c.at("a").s + " / " + c.at("b").s);
    const std::string ov_conflicts = join(ovc);
    if (named != "hunting dog is_a dog;" || some != "some mammal eats meat;some mammal is_a pet;some pet eats meat;some pet is_a mammal;" ||
        geo != "beagle is_a animal;beagle is_a mammal;beagle is_a pet;dog is_a animal;" || h.at("name").d != 1 || h.at("some").d != 4 || h.at("geometry").d != 4 ||
        o.at("info").at("relation_gates").d != 7 || o.at("conflicts").a.size() != 2 || ov_conflicts != "pet not eats meat / dog eats meat;pet not eats meat / some pet eats meat;" ||
        o.at("rims").a.empty())
      fail("the overlap: " + jstr(o));
    page.expect("#ov-out", {"HOLDS f", "by name", "hunting dog is_a dog", "beagle is_a dog", "beagle is_a animal", " at ", "SOME f", "some pet eats meat", "some pet is_a mammal", "CONFLICT f"});
    page.expect("#ov-live", {"7 gates stored", "1 by name", "4 of some of a concept", "4 read off the geometry", "2 conflict"});
    page.expect("#ov-rims", {"RIM KIND", "radius\xC2\xB2"});
    const J& r0 = o.at("rims").a[0];
    printf("# overlap: %s| some: %s| %zu rim(s) in the example, the first RIM %s s%.0f s%.0f around e%.0f radius\xC2\xB2 %s\n", named.c_str(), some.c_str(), o.at("rims").a.size(),
           r0.at("space").s.c_str(), r0.at("a").d, r0.at("b").d, r0.at("around").d, r0.at("r2").s.c_str());
  }
  // Flats and the other end, read off the geometry: "a whale is not a fish" is a flat between the two kinds' spheres; a place
  // in the whale sphere, outside every fish sphere and on its side of the flat (Moby Dick, the blue whale), and a place in the
  // fish sphere on the other side (the shark), is denied the other kind. The orca, in both spheres, is a conflict, not a denial.
  // "Blue whales eat krill" with krill in crustacean reads up the object end: blue whale eats some crustacean.
  {
    const J f = page.js("window.__flats");
    auto sorted = [](const J& a) { std::set<std::string> s; for (auto& x : a.a) s.insert(x.s); std::string r; for (auto& x : s) r += x + ";"; return r; };
    const std::string denies = sorted(f.at("denies")), some_of = sorted(f.at("someOf")), rdenies = sorted(f.at("rdenies")), reverses = sorted(f.at("reverses"));
    std::set<std::string> cs;
    for (auto& c : f.at("conflicts").a) cs.insert(c.at("a").s + " / " + c.at("b").s);
    std::string conflicts;
    for (auto& c : cs) conflicts += c + ";";
    const J& h = f.at("info").at("derived_how");
    if (denies != "Moby Dick not is_a fish;blue whale not is_a fish;shark not is_a whale;" || some_of != "blue whale eats some crustacean;smoking causes some cancer;" ||
        conflicts.find("whale not is_a fish / orca is_a fish;") == std::string::npos || conflicts.find("smoking not causes cancer / smoking causes some cancer;") == std::string::npos ||
        f.at("flats").a.size() != 1 || h.at("flat").d != 3 || h.at("some_object").d != 2 || f.at("info").at("flats").at("denials").d != 1 || f.at("nameSpheres").d < 1)
      fail("the flats: " + jstr(f));
    // a denial of a place relation read down the place spheres of its object (Lyon in France); gates reversed by the schema's
    // relations that read both ways; a denial of a gate read either way is a conflict, never a fact
    if (rdenies != "Marie Curie not born_in Lyon;" || reverses != "Marie Curie spouse_of Pierre Curie;Spain borders France;" ||
        h.at("relation_denial").d != 1 || h.at("reversed").d != 2 || f.at("info").at("relation_denials").at("denials").d != 1 ||
        f.at("info").at("relation_denials").at("read").d != 1 || f.at("rdens").a.size() != 1 || f.at("rdens").a[0].at("inO").d != 1 ||
        conflicts.find("Pierre Curie not spouse_of Marie Curie / Pierre Curie spouse_of Marie Curie;") == std::string::npos ||
        conflicts.find("smoking not causes cancer / smoking causes lung cancer;") == std::string::npos)
      fail("the denials of relations and reversed gates: " + jstr(f));
    page.expect("#fl-out", {"FLAT f", "KIND s", "denies", "DENIES f", "blue whale not is_a fish", "SOMEOF f", "blue whale eats some crustacean", "SPHERE NAME s", "CONFLICT f",
                            "RDENY f", "born_in", "RDENIES f", "Marie Curie not born_in Lyon", "REVERSES f", "Spain borders France"});
    page.expect("#fl-live", {"1 flat(s)", "3 denials read off them", "2 of what is done to some of a concept", "1 read off 1 denial(s) of relations", "2 gate(s) reversed", "conflict(s)"});
    printf("# flats: %s| other end: %s| relation denials: %s| reversed: %s| %zu conflict(s): %s\n", denies.c_str(), some_of.c_str(), rdenies.c_str(), reverses.c_str(), cs.size(), conflicts.c_str());
  }
  // Reads: ask and path on the example, each derived fact with the stored gates it was read through; a name it does not hold.
  page.expect("#ask-out", {"poodle", "4 fact(s), 3 derived", "what ", "poodle is_a dog", "stated", "derived", "via poodle is_a dog \xC2\xB7 dog is_a mammal \xC2\xB7 mammal is_a animal"});
  {
    // What poodle is: the four kinds its sphere lies in, in any order (the spheres list them inner to outer, the meaning has none).
    const J what = page.js("[...document.querySelectorAll('#ask-out div')].map(d => d.textContent).filter(t => t.startsWith('what ')).map(t => t.slice(5).split(', ').sort().join(','))[0] || ''");
    if (what.s != "animal,dog,mammal,pet") fail("#ask-out: poodle is " + jstr(what) + ", not dog, pet, mammal and animal");
  }
  page.expect("#path-out", {"Montmartre \xE2\x86\x92 Europe", "Montmartre located_in Europe", "via Montmartre located_in Paris"});
  page.fill("#ask-name", "Marie Curie");
  page.click("#ask-go");
  page.expect("#ask-out", {"Marie Curie born_in Warsaw", "Marie Curie born_in Poland", "Marie Curie born_in Europe"});
  page.fill("#ask-name", "unicorn");
  page.click("#ask-go");
  page.expect("#ask-out", {"holds no wire named \xE2\x80\x9Cunicorn\xE2\x80\x9D"});
  // Conforma (src/conforma.cpp, docs/conforma.md) in the page's wasm build, through meaning.js: sentences put in a branch of
  // their own, a source run on its program. The text is the native build's, byte for byte (tests/store_test.cpp expects the
  // same lines of the same sentences): spaces by layer, the three curvatures' distances, the layered search with its equals
  // counted, a bounded search that says where it is complete, a rule over a set, a zoom with its conformal tests. A source
  // that mixes two spaces runs nothing and says where.
  {
    const std::string text = "A beagle is a dog. A poodle is a dog. A dog is a mammal. A cat is a mammal. A whale is a mammal. A mammal is an animal. "
                             "A salmon is a fish. A goldfish is a fish. A fish is an animal. A beagle is a pet. A cat is a pet. A goldfish is a pet. "
                             "Rex is a beagle. Paris is located in France. Lyon is located in France. France is located in Europe.";
    const std::string src = "space K = KIND\nspace E = KIND elliptic\nspace F = KIND flat\nspace P = PLACE\nshow K, P\n"
                            "show K.beagle ~ K.poodle, E.beagle ~ E.whale, F.beagle ~ F.whale, cdist(K.beagle, K.whale), P.Paris ~ P.Lyon\n"
                            "show nearest 4 to K.beagle\nshow nearest 4 to K.beagle hops 1\nshow arc(K.Rex, K.salmon)\n"
                            "rule family on K { in mammal => \"mammal\"; in fish => \"fish\"; in pet => \"pet\"; else => \"other\" }\n"
                            "show family(hop down K.animal 2), K.pet crosses K.dog, meet(K.pet, K.fish)\n"
                            "zoom E.mammal { show E.beagle ~ E.poodle }\nexpect K.beagle in K.animal\n";
    const J c = page.js("(async () => { const s = window.__store.on('conforma'); await s.put('kinds', " + jquote(text) + "); const a = await s.conforma(" + jquote(src) + "), "
                        "b = await s.conforma(" + jquote("space K = KIND\nspace P = PLACE\nshow K.dog ~ P.Paris\n") + "); await window.__store.deleteBranch('conforma'); return { a, b }; })()");
    const std::string want =
        "K = KIND, hyperbolic: 11 spheres, 1 certain point, 13 containments, largest scope R = 54, scale factor 1/\xCF\x81, distances in nat\n  layer 0: 6 spheres\n  layer 1: 3 spheres\n"
        "  layer 2: 1 sphere\n  layer 3: 1 sphere\n"
        "P = PLACE, hyperbolic: 4 spheres, 0 certain points, 3 containments, largest scope R = 18, scale factor 1/\xCF\x81, distances in nat\n  layer 0: 2 spheres\n  layer 1: 1 sphere\n"
        "  layer 2: 1 sphere\n"
        "K.beagle ~ K.poodle = 2.197\n"
        "E.beagle ~ E.whale = 1.138922\n"
        "F.beagle ~ F.whale = 0.592593\n"
        "cdist(K.beagle, K.whale) = 3\n"
        "P.Paris ~ P.Lyon = 2.197\n"
        "nearest 4 to K.beagle: 4 values\n  Rex  0.000  1 hop\n  dog  1.099  1 hop\n  pet  1.099  1 hop\n  cat  2.197  2 hops\n"
        "  (3 more as near as the last: among equals the order is by name)\n"
        "nearest 4 to K.beagle hops 1: 4 values, bounded: complete below 2.197\n  Rex  0.000  1 hop\n  dog  1.099  1 hop\n  pet  1.099  1 hop\n  cat  2.197  2 hops\n"
        "  (2 more as near as the last: among equals the order is by name)\n"
        "arc(K.Rex, K.salmon) = 6.592 over 6 hops, through animal\n  up to beagle  0.000  Rex is_a beagle\n  up to dog  1.099  beagle is_a dog\n"
        "  up to mammal  1.099  dog is_a mammal\n  up to animal  1.099  mammal is_a animal\n  down to fish  2.197  fish is_a animal\n  down to salmon  1.099  salmon is_a fish\n"
        "family(hop down K.animal 2): 7 values\n  mammal  mammal\n  fish  fish\n  dog  mammal\n  cat  pet\n  goldfish  fish\n  salmon  fish\n  whale  mammal\n"
        "K.pet crosses K.dog = true\n"
        "meet(K.pet, K.fish) = cross at goldfish\n"
        "zoom E.mammal: 7 values, 3 hops deep, R 54 -> 18, 6 containments, 12 conformal tests, 0 failed\n"
        "E.beagle ~ E.poodle = 0.844373\n"
        "expect K.beagle in K.animal: ok\n"
        "conforma: 14 shown, 1 expected, 0 failed; 19 conformal tests, 0 failed\n";
    if (!(c.at("a").at("ok").t == 'b' && c.at("a").at("ok").d) || c.at("a").at("text").s != want) fail("conforma in the page:\n" + c.at("a").at("text").s + "\nnot\n" + want);
    if ((c.at("b").at("ok").t == 'b' && c.at("b").at("ok").d) || c.at("b").at("text").s != "line 3: ~ needs one space: the first is of K (KIND, hyperbolic), the second of P (PLACE, hyperbolic)\n")
      fail("conforma, a source that mixes two spaces: " + jstr(c.at("b")));
    printf("# conforma: a source run in the page gives the native build's text (%zu bytes); two spaces mixed: nothing runs\n", want.size());
  }
  // The store: one .synprog per branch, each with its digest.
  {
    const J b = page.js("window.__branches");
    std::string names;
    for (auto& x : b.a) { names += x.at("name").s + " "; if (x.at("digest").s.size() != 64) fail("branch " + jstr(x)); }
    if (names.find("main ") != 0 || names.find("conflict ") == std::string::npos || names.find("lab ") == std::string::npos || names.find("overlap ") == std::string::npos || names.find("flats ") == std::string::npos) fail("the branches: " + names);
    page.expect("#store-branches", {"main", "conflict", "lab", "overlap", "flats"});
  }

  // Try it: text read into the branch yours; again under the same name, a version of that document: the program grows, and the
  // new version names the digest of the one before.
  page.click("#try-add");
  page.wait("window.__try && window.__try.result", 30000, "the text read into yours");
  const J t1 = page.js("window.__try");
  {
    const double text = page.js("new TextEncoder().encode(document.getElementById('try-text').value).length").d;
    const J& q = t1.at("info");
    if (q.at("text_bytes").d != text || q.at("previous").s != std::string(64, '0') || q.at("bytes").d > 4096 || q.at("derived").d < 1 || t1.at("result").at("bytes").d != text)
      fail("the text read: " + jstr(t1));
  }
  page.expect("#try-sum", {"the branch yours", "budget: max(text / 1000, 4 KiB)", "read off the geometry"});
  page.fill("#try-ask-name", "Copernicus");
  page.click("#try-ask-go");
  page.expect("#try-ask-out", {"Copernicus born_in Torun", "Copernicus born_in Europe", "derived"});
  page.fill("#try-text", "Copernicus died in Frombork. Frombork is located in Poland.");
  page.js("window.__try = null, true");
  page.click("#try-add");
  page.wait("window.__try && window.__try.result", 30000, "a second version read into yours");
  {
    const J t2 = page.js("window.__try");
    const J &a = t1.at("info"), &q = t2.at("info");
    if (q.at("previous").s != a.at("digest").s || q.at("versions_put").d != 2 || q.at("text_bytes").d != a.at("text_bytes").d + t2.at("result").at("bytes").d || q.at("facts").d <= a.at("facts").d)
      fail("the second version: " + jstr(q) + " | the first: " + jstr(a));
  }
  // A document streamed in parts of at most 512 bytes, the program written every KiB: each part is read and let go, at most two
  // parts' text and the one being read are held, and each version names the one before.
  {
    const J r = page.js("(async () => { let t = ''; for (let i = 0; i < 40; i++) t += 'Part ' + i + '. Window Service ' + i + ' depends on Ledger DB. Rome is located in Italy.\\n\\n'; "
                        "const before = window.__try.info.text_bytes, r = await window.__read([{ ref: 'notes/ingest.txt', source: new Blob([t]).stream() }], { maxSegment: 512, batch: 2, commitBytes: 1024 }); "
                        "return { text: t.length, before, r, info: window.__try.info }; })()");
    const J &x = r.at("r"), &q = r.at("info");
    if (x.at("error").t == 's' || x.at("parts").d < 5 || x.at("bytes").d != r.at("text").d || x.at("commits").d < 2 || x.at("peak_held").d > (2 + 2) * 512 ||
        q.at("text_bytes").d != r.at("before").d + r.at("text").d || q.at("bytes").d > std::max(q.at("text_bytes").d / 1000, 4096.0))
      fail("the streamed document: " + jstr(r));
    page.expect("#try-progress", {"part(s); the program is now"});
    printf("# try: %.0f B streamed in %.0f parts (at most %.0f B held), %.0f versions written; the program is %.0f B for %.0f B read\n", x.at("bytes").d, x.at("parts").d, x.at("peak_held").d,
           x.at("commits").d, q.at("bytes").d, q.at("text_bytes").d);
  }
  // Stop: a stream that would go on for 64 MiB is stopped after its first pieces; what came before is in the program.
  {
    const J r = page.js("(async () => { const before = window.__try.info.text_bytes; let k = 0; const piece = new TextEncoder().encode('Rome is located in Italy. '.repeat(2520) + '\\n\\n'); "
                        "const src = new ReadableStream({ pull(c) { if (k++ === 3) setTimeout(() => document.getElementById('try-stop').click(), 0); if (k > 1024) c.close(); else return new Promise(res => setTimeout(() => { c.enqueue(piece); res(); }, 5)); } }); "
                        "const r = await window.__read([{ ref: 'notes/endless.txt', source: src }]); return { r, k, before, after: window.__try && window.__try.info.text_bytes, said: document.getElementById('try-progress').textContent }; })()");
    if (r.at("r").at("error").s != "stopped" || r.at("k").d >= 1024 || r.at("said").s.find("Stopped: what came before is in the program.") == std::string::npos || !(r.at("after").d > r.at("before").d))
      fail("stopping a read: " + jstr(r));
  }
  // The program downloaded is the branch's, and opened again it is read and checked whole without storing it; a copy with one
  // byte changed is refused.
  {
    const J d = page.js("(async () => { const b = await window.__store.on('yours').exportProgram(), i = (await window.__store.on('yours').info()).program; "
                        "const open = async (bytes, name) => { window.__opened = null; const dt = new DataTransfer(); dt.items.add(new File([bytes], name)); const e = document.getElementById('try-open'); e.files = dt.files; e.dispatchEvent(new Event('change')); "
                        "for (let t = 0; t < 200 && !window.__opened && !/Refused/.test(document.getElementById('try-sum').textContent); t++) await new Promise(r => setTimeout(r, 50)); return window.__opened; }; "
                        "const ok = await open(b, 'yours.synprog'); const bad = b.slice(); bad[bad.length - 40] ^= 1; const refused = await open(bad, 'changed.synprog'); "
                        "return { len: b.length, info: i, ok, refused, said: document.getElementById('try-sum').textContent }; })()");
    if (d.at("len").d != d.at("info").at("bytes").d || d.at("ok").t != 'o' || d.at("ok").at("info").at("digest").s != d.at("info").at("digest").s || d.at("refused").t == 'o' ||
        d.at("said").s.find("Refused, nothing of it run: digest mismatch") == std::string::npos)
      fail("download and open: " + jstr(d));
  }
  const size_t streamed = fineweb_test(page);
  // Start over: the branch is gone from the store.
  page.click("#try-clear");
  page.wait("!window.__branches.some(b => b.name === 'yours')", 30000, "the branch yours deleted");
  layout_test(page);

  // Bounded memory in wasm (where size_t is 32 bits): an engine of the test's own, in memory, ingests a document part by part,
  // writing its program every KiB: each version holds the digest of the one before, and at most (2 + 2) parts' text is held.
  {
    const J w = page.js("(async () => { const m = await __loadMeaning(), st = await m.openStore({}); let t = ''; "
                        "for (let i = 0; i < 40; i++) t += 'Part ' + i + '. Window Service ' + i + ' depends on Ledger DB.\\n\\n'; "
                        "const r = await st.ingest([{ref: 'w/doc', source: t}], {maxSegment: 512, batch: 2, commitBytes: 1024}), v = await st.verify(), a = await st.ask('Ledger DB'); await st.close(); "
                        "return { text: t.length, r, v, found: a.found, facts: a.facts_total }; })()");
    const J& r = w.at("r");
    if (r.at("commits").d < 2 || r.at("bytes").d != w.at("text").d || r.at("peak_held").d > (2 + 2) * 512 || !w.at("v").at("ok").d || w.at("v").at("previous").s == std::string(64, '0') ||
        !w.at("found").d || w.at("facts").d < 1)
      fail("bounded ingest in wasm: " + jstr(w));
    printf("# wasm ingest: %.0f B in %.0f parts, %.0f versions, at most %.0f B held; Ledger DB has %.0f fact(s)\n", r.at("bytes").d, r.at("parts").d, r.at("commits").d, r.at("peak_held").d, w.at("facts").d);
  }
  // A store kept in this browser outlives the page: meaning.js's persist 'auto' (on disk in OPFS when the page is cross-origin
  // isolated and so threaded, else IndexedDB), written by an engine of the test's own, reopened after a reload with the same
  // program; then forgotten.
  {
    const std::string open = "(async () => { const m = await __loadMeaning(), s = await m.openStore({ persist: 'auto', path: '/persist-test' }); ";
    const J a = page.js(open + "const r = await s.put('p/doc', 'Gdansk is located in Poland. Poland is located in Europe.'); const i = (await s.info()).program; await s.close(); return { saved: s.saved, note: s.note, digest: i.digest, text: i.text_bytes }; })()");
    const bool iso = page.js("crossOriginIsolated").d != 0;
    if (a.at("saved").s != (iso ? "opfs" : "idb")) fail("the store was not kept " + std::string(iso ? "in OPFS" : "in IndexedDB") + ": " + jstr(a));
    page.go(url);
    page.wait_engine();
    const J b = page.js(open + "const i = (await s.info()).program, v = await s.verify(), q = await s.ask('Gdansk'); await s.close(); return { digest: i.digest, text: i.text_bytes, ok: v.ok, facts: q.facts_total }; })()");
    if (b.at("digest").s != a.at("digest").s || b.at("text").d != a.at("text").d || !b.at("ok").d || b.at("facts").d < 2) fail("after a reload: " + jstr(b) + " | before: " + jstr(a));
    page.js("import('./meaning.js').then(m => m.forgetStorage('/persist-test')).then(() => true)");
    printf("# storage: %s; a store kept by meaning.js outlives a reload\n", iso ? "on disk in this browser (OPFS)" : "IndexedDB");
  }
  page.wait("window.__example", 60000, "the example after the reload");
  const std::string digest = page.js("window.__example.info.digest").s;
  if (!br.errors.empty()) fail("page errors: " + br.errors[0]);
  page.close();
  printf("# page: %zu B of FineWeb-Edu streamed in the page\n", streamed);
  printf("page e2e passed\n");
  return digest;
}

// A second browser, of a profile of its own: the same text gives the same program, byte for byte (its digest), and the same
// gates for every sentence.
void second_browser_test(Browser& br, const std::string& url, const std::string& digest) {
  Page page(br);
  page.go(url);
  page.wait_engine();
  page.wait("window.__done", 120000, "the page");
  const std::string d = page.js("window.__example.info.digest").s;
  if (d != digest) fail("the example's program in a second browser: " + d + ", in the first " + digest);
  if (!br.errors.empty()) fail("page errors (second browser): " + br.errors[0]);
  page.close();
  printf("# second browser: the same example program, digest %s\n", d.substr(0, 16).c_str());
}

int run_suite(Browser& br, const std::string& url, const std::string& digests) {
  br.echo = true;
  Page page(br);
  page.go(url);
  int status = -1;
  const long limit = getenv("MEANING_DRIVER_TIMEOUT") ? atol(getenv("MEANING_DRIVER_TIMEOUT")) : 1800;
  const auto end = Clock::now() + std::chrono::seconds(limit);
  size_t seen = 0;
  while (status < 0) {
    br.pump(200);
    for (; seen < br.console.size(); seen++) if (has_prefix(br.console[seen], "# exit ")) status = atoi(br.console[seen].c_str() + 7);
    if (!br.errors.empty()) { printf("page error: %s\n", br.errors[0].c_str()); return 1; }
    if (Clock::now() > end) { printf("timed out after %ld s\n", limit); return 1; }
  }
  if (!digests.empty()) {  // every digest the native run printed must be printed the same here
    FILE* f = fopen(digests.c_str(), "rb");
    if (!f) { printf("cannot read %s\n", digests.c_str()); return 1; }
    std::string all; char b[65536]; size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) all.append(b, k);
    fclose(f);
    int n = 0, bad = 0;
    for (size_t a = 0; a < all.size();) {
      size_t z = all.find('\n', a); if (z == std::string::npos) z = all.size();
      const std::string line = all.substr(a, z - a);
      a = z + 1;
      if (!has_prefix(line, "# ") || line.find("digest") == std::string::npos) continue;
      n++;
      if (std::find(br.console.begin(), br.console.end(), line) == br.console.end()) { bad++; printf("not the native digest: %s\n", line.c_str()); }
    }
    printf("# %d native digests, %d the same in the browser\n", n, n - bad);
    if (bad || !n) return 1;
  }
  return status;
}
}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (argc < 3 || (mode != "page" && mode != "run") || (mode == "run" && argc < 4)) {
    fprintf(stderr, "usage: driver page <url | site directory>\n       driver run <directory> <query> [--digests file]\n");
    return 2;
  }
  try {
    const std::string target = argv[2];
    const bool url = has_prefix(target, "http://") || has_prefix(target, "https://");
    Server server;
    if (!url) server.start(target);
    Browser br;
    br.launch();
    if (mode == "page") {
      const std::string digest = page_test(br, url ? target : server.url());
      Browser second;  // a second browser, of a profile of its own
      second.launch();
      second_browser_test(second, url ? target : server.url(), digest);
      return 0;
    }
    std::string digests;
    for (int i = 4; i + 1 < argc; i++) if (std::string(argv[i]) == "--digests") digests = argv[i + 1];
    return run_suite(br, (url ? target : server.url()) + "run.html?" + argv[3], digests);
  } catch (const std::exception& e) {
    printf("FAILED: %s\n", e.what());
    fflush(stdout);
    return 1;
  }
}
