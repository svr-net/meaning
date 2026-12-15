// Drives Chromium from C++, with no Node and no Playwright: the DevTools protocol over --remote-debugging-pipe (fds 3 and 4,
// NUL-separated JSON), read with the engine's own JSON reader. Two modes:
//   driver page <url | site directory>     the page test: the analysis, the demo, every reasoning panel, Query, Ask, the
//                                           golden set, and a wrong golden answer shown as a disagreement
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
  // The first element matching sel whose text contains has (and, with inner, that contains a match of inner).
  row(sel, has, inner) { for (const e of document.querySelectorAll(sel)) if ((!has || e.textContent.includes(has)) && (!inner || e.querySelector(inner))) return e; throw new Error('no ' + sel + ' with ' + (has || inner)); },
  // The page shows one section per menu item: open picks the menu item of the section holding sel, as a person would.
  open(sel) { const e = this.q(sel), s = e.closest('main>section'); if (s && s.hidden) this.q('#nav a[href="#' + s.id + '"]').click();
    for (let d = e.closest('details'); d; d = d.parentElement.closest('details')) d.open = true; return true; },
  shown(sel) { const s = this.q(sel).closest('main>section'); return !s || !s.hidden; },
  // The section shown alone, or why not; and what sticks out of it or the page (a table wider than its card scrolls inside it).
  alone() { const v = [...document.querySelectorAll('main>section')].filter(s => !s.hidden); return v.length === 1 && location.hash === '#' + v[0].id ? v[0].id : v.map(s => s.id).join() + ' at ' + location.hash; },
  overflow() {
    const s = document.querySelector('main>section:not([hidden])'), W = innerWidth, page = document.documentElement.scrollWidth;
    if (page <= W && s.scrollWidth <= s.clientWidth + 1) return '';
    const R = Math.min(s.getBoundingClientRect().right, W) + 1;
    const clipped = e => { for (let p = e.parentElement; p && p !== s; p = p.parentElement) if (getComputedStyle(p).overflowX !== 'visible') return true; return false; };
    const e = [...s.querySelectorAll('*')].find(e => e.getBoundingClientRect().right > R && !clipped(e));
    return `#${s.id} at ${W} px: page ${page} px wide, section ${s.scrollWidth} > ${s.clientWidth}` +
      (e ? `; first out: <${e.tagName.toLowerCase()}${e.id ? '#' + e.id : ''}${e.className && typeof e.className === 'string' ? '.' + e.className.replace(/ /g, '.') : ''}> right ${Math.round(e.getBoundingClientRect().right)}: ${e.textContent.trim().slice(0, 60)}` : '');
  },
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
  // Opens the section holding sel from the menu (the page shows one at a time) and waits until it is shown.
  void open(const std::string& sel) {
    wait("document.querySelector(" + jquote(sel) + ")", 30000, sel);
    js("__d.open(" + jquote(sel) + ")");
    try { wait("__d.shown(" + jquote(sel) + ")", 10000, "the section of " + sel); }
    catch (const Failure& f) { fail(std::string(f.what()) + ": showing " + js("__d.alone()").s); }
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

// The wrong golden answer the second page sees: the impact case wants Retention Policy where the engine (rightly) says Archive
// Job. The verdict is recomputed as the engine's checker would (missing and extra), so the page must show a disagreement.
const char* FAULT = R"JS(<script>
window.__goldenFault = g => {
  const r = g.results.find(x => x.q === 'What does a change to Ledger DB affect?');
  const c = r && r.checks.find(x => Array.isArray(x.want) && x.want.includes('Archive Job'));
  if (!c) throw new Error('the golden set no longer has the impact case this test edits');
  c.want = c.want.map(x => x === 'Archive Job' ? 'Retention Policy' : x);
  c.missing = ['Retention Policy']; c.extra = ['Archive Job']; c.ok = false;
  if (r.ok) { r.ok = false; g.summary.passed--; const gr = g.summary.groups.find(x => x.group === r.group); if (gr) gr.passed--; }
  g.summary.checks_passed--;
  return g;
};
</script>)JS";

// The FineWeb-Edu picker. A site built with the sample (the build fetches it when it can) serves ./fineweb/index.json: the picker
// lists every document; a pick loads its text verbatim into the source box under "Workspace: fineweb" and extracts it; stored, the
// documents land in that workspace alone, its views show only them, main's audit and contexts are exactly what they were, and the
// contexts overview (which lists every workspace's) has theirs under fineweb. A site without the sample must say so
// (MEANING_REQUIRE_FINEWEB=1 fails then).
void fineweb_test(Page& page) {
  page.wait("document.getElementById('fwsel') || /No FineWeb-Edu samples/.test(document.getElementById('fw').textContent)", 30000, "the FineWeb-Edu picker");
  const J idx = page.js("fetch('./fineweb/index.json').then(r => r.ok ? r.json() : []).catch(() => [])");
  if (idx.t != 'a' || idx.a.empty()) {
    page.expect("#fw", {"No FineWeb-Edu samples available"});
    const char* req = getenv("MEANING_REQUIRE_FINEWEB");
    if (req && *req == '1') fail("no FineWeb-Edu sample in this site (./fineweb/index.json)");
    printf("# fineweb: no sample in this site, and the page says so: picker not checked\n");
    return;
  }
  const size_t n = idx.a.size();
  if ((size_t)page.count("#fwsel option") != n) fail("#fwsel lists " + std::to_string(page.count("#fwsel option")) + " documents, index.json " + std::to_string(n));
  for (size_t i : {(size_t)0, n - 1}) {
    const J& d = idx.a[i];
    const std::string opt = page.js("document.querySelectorAll('#fwsel option')[" + std::to_string(i) + "].textContent").s;
    if (opt.find(d.at("file").s) != 0 || opt.find(" \xC2\xB7 " + std::to_string((long long)d.at("bytes").d) + " B \xC2\xB7 ") == std::string::npos)
      fail("#fwsel option " + std::to_string(i) + ": " + opt);
  }
  // Main's own audit (its summary and checks; the contexts overview under them lists every workspace's) and main's rows there.
  const std::string main_view = "(() => { const a = document.getElementById('audit'); let t = ''; "
                                "for (const e of a.children) { if (e.tagName === 'P' && /^Contexts\\b/.test(e.textContent)) break; t += e.textContent + '\\n'; } "
                                "for (const r of a.querySelectorAll('tr')) if (r.cells.length > 5 && r.cells[1].textContent === 'main') t += r.textContent + '\\n'; "
                                "return t.replace(/[ \\t]+/g, ' '); })()";
  const std::string main_audit = page.js(main_view).s;
  if (main_audit.find("Open conflicts") == std::string::npos) fail("main's audit, read before: " + brief(main_audit));
  const size_t picks = std::min<size_t>(2, n);
  std::vector<std::string> refs;
  for (size_t i = 0; i < picks; i++) {
    const J& d = idx.a[i];
    const std::string file = d.at("file").s, ref = d.at("url").s.empty() ? d.at("id").s : d.at("url").s;
    refs.push_back(ref);
    page.select_index("#fwsel", (int)i);
    page.wait("document.getElementById('ref').value === " + jquote(ref) + " && /Workspace: fineweb/.test(document.getElementById('out').textContent) && !document.getElementById('save').disabled",
              30000, file + " loaded and extracted");
    const J same = page.js("fetch('./fineweb/' + " + jquote(file) + ").then(r => r.text()).then(t => document.getElementById('src').value === 'Workspace: fineweb\\n' + t)");
    if (same.t != 'b' || !same.d) fail("the source box is not " + file + " under Workspace: fineweb: " + brief(page.value("#src"), 200));
    page.click("#save");
    page.wait("document.getElementById('wsbar').textContent.includes(" + jquote("fineweb \xC2\xB7 " + std::to_string(i + 1) + " sources") + ")", 30000, file + " stored in the fineweb workspace");
  }
  // Their workspace: its audit counts only them, the store lists only them, the graph offers none of main's entities.
  page.select("#wssel", "fineweb");
  page.wait("/\\bin " + std::to_string(picks) + " sources\\b/.test(document.getElementById('audit').textContent)", 30000, "the fineweb workspace's audit");
  for (auto& r : refs) page.expect("#store", {r, "fineweb"});
  page.expect("#store", {"source(s) in other workspaces not shown"});
  if (page.text("#store").find("demo/arch") != std::string::npos) fail("#store lists main's sources in the fineweb workspace");
  if (page.text("#graph-ent").find("Ledger DB") != std::string::npos) fail("#graph-ent offers main's entities in the fineweb workspace");
  // Main: nothing aged, conflicted, broke a rule or was counted, and its contexts are as they were; the overview lists the
  // documents' own contexts, in their workspace.
  page.select("#wssel", "main");
  try { page.wait(main_view + " === " + jquote(main_audit), 30000, "main's audit"); }
  catch (const Failure&) {
    const std::string now = page.js(main_view).s;
    size_t at = 0;
    while (at < main_audit.size() && at < now.size() && main_audit[at] == now[at]) at++;
    const size_t from = at > 200 ? at - 200 : 0;
    fail("the FineWeb documents changed main's audit at character " + std::to_string(at) + "\n  before: ..." + brief(main_audit.substr(from), 500) + "\n  after:  ..." + brief(now.substr(from), 500));
  }
  const J fw = page.js("[...document.querySelectorAll('#audit tr')].filter(r => r.cells.length > 5 && r.cells[1].textContent === 'fineweb').map(r => r.cells[0].textContent + ' ' + r.cells[3].textContent)");
  size_t in_contexts = 0;
  for (const J& r : fw.a) in_contexts += (size_t)atoi(r.s.substr(r.s.rfind(' ') + 1).c_str());
  if (fw.t != 'a' || fw.a.empty() || in_contexts != picks) fail("the contexts overview lacks the fineweb documents: " + jstr(fw));
  printf("# fineweb: %zu documents in the picker; %zu stored in the fineweb workspace (%zu context(s)), main's audit unchanged\n", n, picks, fw.a.size());
}

// The long FineWeb-Edu documents (./fineweb/large/, 30-110 KB each; a site built with the cached sample serves them): the
// second picker lists them; the longest and the shortest are loaded verbatim, extracted and stored in the fineweb workspace;
// each time the branch's meaning program is at most a thousandth of the text it has read, or 4 KiB. A site without them must
// not list them (MEANING_REQUIRE_FINEWEB=1 fails then).
size_t fineweb_large_test(Page& page) {
  const J idx = page.js("fetch('./fineweb/large/index.json').then(r => r.ok ? r.json() : []).catch(() => [])");
  if (idx.t != 'a' || idx.a.empty()) {
    if (page.count("#fwlsel") != 0) fail("#fwlsel is shown without ./fineweb/large/index.json");
    const char* req = getenv("MEANING_REQUIRE_FINEWEB");
    if (req && *req == '1') fail("no long FineWeb-Edu documents in this site (./fineweb/large/index.json)");
    printf("# fineweb-large: no long documents in this site: not checked\n");
    return 0;
  }
  page.wait("document.getElementById('fwlsel')", 30000, "the long documents' picker");
  const size_t n = idx.a.size();
  if ((size_t)page.count("#fwlsel option") != n) fail("#fwlsel lists " + std::to_string(page.count("#fwlsel option")) + " documents, index.json " + std::to_string(n));
  size_t longest = 0, shortest = 0, total = 0;
  for (size_t i = 0; i < n; i++) {
    const double b = idx.a[i].at("bytes").d;
    total += (size_t)b;
    if (b > idx.a[longest].at("bytes").d) longest = i;
    if (b < idx.a[shortest].at("bytes").d) shortest = i;
    const std::string opt = page.js("document.querySelectorAll('#fwlsel option')[" + std::to_string(i) + "].textContent").s;
    if (opt.find(idx.a[i].at("file").s) != 0 || opt.find(" \xC2\xB7 " + std::to_string((long long)b) + " B \xC2\xB7 ") == std::string::npos) fail("#fwlsel option " + std::to_string(i) + ": " + opt);
  }
  if (idx.a[shortest].at("bytes").d < 30000) fail("a long document of " + jstr(idx.a[shortest].at("bytes")) + " bytes");
  page.expect("#fwl", {"Long documents", std::to_string(n) + " FineWeb-Edu documents of 8,000 tokens or more"});
  const int before = atoi(page.js("(/fineweb \\u00b7 (\\d+) sources/.exec(document.getElementById('wsbar').textContent) || [0, 0])[1]").s.c_str());
  int stored = before;
  for (size_t i : {longest, shortest}) {
    const J& d = idx.a[i];
    const std::string file = d.at("file").s, ref = d.at("url").s.empty() ? d.at("id").s : d.at("url").s;
    const double t0 = page.js("performance.now()").d;
    page.select_index("#fwlsel", (int)i);
    page.wait("document.getElementById('ref').value === " + jquote(ref) + " && /Workspace: fineweb/.test(document.getElementById('out').textContent) && !document.getElementById('save').disabled",
              60000, file + " loaded and extracted");
    const double ms = page.js("performance.now()").d - t0;
    const J same = page.js("fetch('./fineweb/large/' + " + jquote(file) + ").then(r => r.text()).then(t => document.getElementById('src').value === 'Workspace: fineweb\\n' + t)");
    if (same.t != 'b' || !same.d) fail("the source box is not " + file + " under Workspace: fineweb: " + brief(page.value("#src"), 200));
    const int rows = page.count("#out tr");
    if (rows < 100) fail(file + ": " + std::to_string(rows) + " rows extracted from " + jstr(d.at("bytes")) + " bytes");
    page.click("#save");
    stored++;
    page.wait("document.getElementById('wsbar').textContent.includes(" + jquote("fineweb \xC2\xB7 " + std::to_string(stored) + " sources") + ")", 60000, file + " stored in the fineweb workspace");
    page.wait("window.__store && window.__store.program && window.__store.program.text_bytes >= " + std::to_string((long long)d.at("bytes").d), 60000, file + " in the meaning program");
    const J p = page.js("window.__store.program");
    if (p.at("bytes").d > std::max(p.at("text_bytes").d / 1000, 4096.0) || p.at("format").d != 12) fail(file + ": the meaning program " + jstr(p));
    printf("# fineweb-large: %s, %.0f bytes extracted in %.0f ms (%d rows); stored, the meaning program is %.0f B for %.0f B of text read\n",
           file.c_str(), d.at("bytes").d, ms, rows, p.at("bytes").d, p.at("text_bytes").d);
  }
  printf("# fineweb-large: %zu long documents in the picker (%zu bytes); the longest and the shortest stored (fineweb: %d sources)\n", n, total, stored);
  return (size_t)(idx.a[longest].at("bytes").d + idx.a[shortest].at("bytes").d);
}

// The menu: each item shows its section alone (the address names it), Back returns to the section before, and at a phone's width
// and a desktop's nothing sticks out of a section or the page (a table wider than its card scrolls inside it). Run last, with every
// panel filled and every <details> opened.
void menu_test(Page& page) {
  page.js("document.querySelectorAll('main details').forEach(d => d.open = true), true");
  const J ids = page.js("[...document.querySelectorAll('#nav a')].map(a => a.hash.slice(1))");
  if (ids.t != 'a' || ids.a.size() < 10 || (size_t)page.count("main>section") != ids.a.size()) fail("menu items: " + jstr(ids) + ", sections: " + std::to_string(page.count("main>section")));
  for (const int w : {360, 1280}) {
    page.b.call("Emulation.setDeviceMetricsOverride", "{\"width\":" + std::to_string(w) + ",\"height\":800,\"deviceScaleFactor\":1,\"mobile\":" + (w < 600 ? "true" : "false") + "}", page.session);
    for (const J& id : ids.a) {
      page.js("__d.q('#nav a[href=\"#" + id.s + "\"]').click(), true");
      try { page.wait("__d.alone() === " + jquote(id.s), 10000, id.s + " shown alone"); }
      catch (const Failure& f) { fail(std::string(f.what()) + ": showing " + page.js("__d.alone()").s); }
      const std::string out = page.js("__d.overflow()").s;
      if (!out.empty()) fail("sticks out: " + out);
    }
  }
  const std::string before = ids.a[ids.a.size() - 2].s;
  page.js("history.back(), true");
  page.wait("__d.alone() === " + jquote(before), 10000, "Back to " + before);
  page.b.call("Emulation.clearDeviceMetricsOverride", "{}", page.session);
  printf("# menu: %zu sections, one per menu item; nothing sticks out at 360 or 1280 px; Back returns to the section before\n", ids.a.size());
}

void engine_test(Page& page);
void page_test(Browser& br, const std::string& url) {
  Page page(br);
  page.go(url);
  page.wait_engine();
  const std::string status = page.text("#status");
  if (page.js("document.body.dataset.engine").s != "ready") fail("the engine did not load: " + status);
  if (!status.empty()) fail("the header shows a status once the engine is ready: " + status);  // no "WebAssembly ready."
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

  page.fill("#ref", "e2e-note");
  page.fill("#src", "We decided to use Postgres. However, this is unverified.");
  page.click("#run");
  page.wait("document.getElementById('out').textContent.trim().length > 0", 30000, "#out");
  // Editing after Extract must not store text whose analysis was never shown (or reason over the old analysis).
  page.fill("#src", "We decided to use Postgres. However, this is unverified. Billing App depends on Ledger DB. Billing App must not exceed 200 ms. "
                    "Priya approved the PCI DSS scope for Billing App. Billing App does not use Redis on iOS clients.");
  if (!page.disabled("#save")) fail("Store stayed enabled after the source was edited");
  page.click("#run");
  page.click("#save");
  page.wait("/^Stored: the meaning program is now/.test(document.getElementById('status').textContent)", 30000, "the source stored");
  // The analysis: entities with canonical ids and types, typed relations with strength and polarity, statements with modality,
  // quantities, actors, standards and client scope.
  page.expect("#out", {"Analyzer:", "Schema: 3", "billing-app", "ledger-database", "datastore", "depends_on", "decided", "caveat", "Details", "\xE2\x89\xA4 200 ms",
                       "Priya (approver)", "PCI DSS", "client: iOS", "person", "standard", "/not\\s*uses/"});
  const std::string span = page.js("__d.q('#out td small[title]').getAttribute('title')").s;
  if (!std::regex_search(span, std::regex("Postgres|unverified|Billing"))) fail("provenance hover is not the source span: " + span);

  // The demo (the golden set's sources): nine commits over eight sources, then every reasoning panel.
  page.click("#demo");
  page.wait("document.getElementById('status').textContent === 'Demo sources stored.'", 60000, "the demo sources");
  // Start sums up what the reasoner found, and its question box asks in Ask & query.
  page.expect("#start-sum", {"/\\d+ statements about \\d+ entities in main:/", "open conflict", "override", "rule break", "See the reasoning"});
  {
    const std::string sum = page.text("#start-sum"), opt = page.js("document.querySelector('#wssel option[value=main]').textContent").s;
    std::smatch m;
    if (!std::regex_search(sum, m, std::regex("(\\d+) statements")) || opt.find(", " + m[1].str() + " statements") == std::string::npos)
      fail("#start-sum does not count main's current statements: " + sum + " | " + opt);
  }
  page.fill("#start-q", "What depends on Ledger DB?");
  page.click("#start-ask");
  page.expect("#ans", {"impact", "Payment Gateway", "Checkout Service", "reproduced by impact.report"});
  if (page.js("document.getElementById('s-ask').hidden ? 1 : 0").d != 0) fail("the Start question did not show Ask & query");
  page.expect("#changes", {"demo/arch", "source edit", "200 \xE2\x86\x92 250", "+ relation Ledger DB depends_on Checkout Service", "weight 1 \xE2\x86\x92 0.6"});
  if (std::regex_search(page.text("#changes"), std::regex("@(old|new)\\b"))) fail("#changes cites the synthetic commits of a record diff");
  page.expect("#sup", {"explicit", "Payment Gateway supersedes Legacy Billing", "update", "450 \xE2\x86\x92 250", "owner change", "Team Alpha \xE2\x86\x92 Team Beta", "superseding commit",
                       "retraction", "Ledger DB blocks Archive Job", "no longer holds: \xE2\x80\x9CLedger DB no longer blocks Archive Job.\xE2\x80\x9D"});
  page.expect("#conf", {"Unresolved", "scope overlap", "Context differences", "scope conditional", "region EU vs US",
                        "relation Archive Job depends_on Payment Gateway stated and denied", "Resolved by a later statement", "asserted on Load Test Report, Metrics Pipeline"});
  page.expect("#guard", {"Latency of Checkout Service is now 250 ms.", "inherited via Metrics Pipeline measures Checkout Service", "rule", "/0\\.\\d+ \xE2\x86\x92 0\\.\\d+/"});
  // Changing Ledger DB affects what depends on it; changing Retention Policy affects Ledger DB, so the constraint is on its paths.
  // The graph: the entity with the widest impact first; Ledger DB's critical path, a denial, a retraction; a click recentres it.
  page.wait("document.querySelectorAll('#graph g.gn').length > 3", 30000, "the graph");
  page.js("document.querySelector('#impact button.graphq[data-e=\"Ledger DB\"]').click()");
  page.wait("document.getElementById('graph-ent').value === 'Ledger DB'", 10000, "Ledger DB's graph");
  if (page.count("#graph path.crit") != 2) fail("#graph critical path: " + std::to_string(page.count("#graph path.crit")) + " edges, expected 2");
  if (page.count("#graph path.denied") < 1 || page.count("#graph path.retracted") < 1 || page.count("#graph path.superseded") < 1) fail("#graph lacks a denied, retracted or superseded edge");
  page.expect("#graph", {"Payment Gateway", "Retention Policy", "critical path of its impact", "not depends on"});
  page.js("document.querySelector('#graph g.gn[data-name=\"Payment Gateway\"]').dispatchEvent(new MouseEvent('click', {bubbles: true}))");
  page.wait("document.getElementById('graph-ent').value === 'Payment Gateway'", 10000, "the graph recentred");
  page.expect("#impact", {"Ledger DB", "Blast radius", "Payment Gateway depends_on Ledger DB (0.6)", "Retention Policy constrains Ledger DB", "/Ledger DB \xE2\x86\x92 \\S.* \xE2\x86\x92 Ledger DB/"});
  const std::string policy = page.js("__d.row('#impact tr', 'Retention Policy').textContent").s;
  if (policy.find("Ledger DB (1 hop, strength 1)") == std::string::npos || policy.find("Checkout Service (3 hops, strength 0.6)") == std::string::npos ||
      policy.find("Retention Policy constrains Ledger DB") == std::string::npos)
    fail("#impact Retention Policy row: " + policy);
  // Rule bounds: the 30-minute TTL breaks the 15-minute rule; the bare 300 ms bound only may apply to cache TTLs.
  page.expect("#rules", {"definite", "\xE2\x80\x9CWe will set the cache TTL to 30 minutes for Checkout Service.\xE2\x80\x9D", "breaks \xE2\x80\x9C" "Do not cache past 15 minutes.\xE2\x80\x9D", "possible",
                         "not said to measure the same thing", "\xE2\x80\x9C" "Availability of Ledger DB was 99.5% in H1 2025.\xE2\x80\x9D", "breaks \xE2\x80\x9C" "Availability of Ledger DB must be at least 99.9%.\xE2\x80\x9D"});
  // Conflict lifecycle: the latency conflict closed when arch stopped saying 200 ms; the relation clash is open.
  page.expect("#life", {"closed", "no longer stated \xE2\x80\x9CLatency of Checkout Service is 200 ms.\xE2\x80\x9D", "open", "relation Archive Job depends_on Payment Gateway", "context difference"});
  page.select("#whatif-ent", "Ledger DB");
  page.expect("#whatif", {"lose confidence if Ledger DB is wrong", "Retention Policy constrains Ledger DB.", "/0\\.8 \xE2\x86\x92 0\\.64/", "Payment Gateway"});
  // The last commit is the inference stack's model upgrade (a workspace of its own, see the audit below).
  page.expect("#evo", {"Sources changed: infer/upgrade", "+ claim", "Llama Server now runs model version 2.1."});
  page.select("#evofrom", "");  // everything since the empty store
  page.expect("#evo", {"Sources changed: demo/arch, demo/cache, demo/ops, demo/org, demo/plan, demo/review, demo/slo, demo/sre, e2e-note, infer/bench", "infer/upgrade",
                       "Availability of Ledger DB must be at least 99.9%.", "new conflict", "asserted on Load Test Report, Metrics Pipeline"});
  page.select_index("#evofrom", 3);  // since demo/ops: the latency conflict it opened is resolved by the update
  page.expect("#evo", {"resolved conflict", "Checkout Service", "value 200 \xE2\x86\x92 250"});
  // Store audit: the demo leaves three open conflicts (one asserted), a stale dependency, a superseded decision and four rule
  // violations. The undated e2e note was committed today, so the audit is as of today: Q3 2024 and H1 2025 have both ended.
  page.expect("#audit", {"Needs attention", "Open conflicts", "Stale dependencies", "Superseded decisions", "Expired time windows", "Orphaned entities", "Rule violations", "Resolved conflicts"});
  auto row = [&](const std::string& check) { return "__d.row('#audit tr', " + jquote(check) + ")"; };
  for (auto& [check, n] : std::vector<std::pair<std::string, int>>{{"Open conflicts", 3}, {"Stale dependencies", 1}, {"Superseded decisions", 1}, {"Expired time windows", 2}, {"Rule violations", 4}}) {
    const std::string count = page.js(row(check) + ".querySelectorAll('td')[1].textContent").s;
    if (atoi(count.c_str()) != n || count.empty()) fail("#audit " + check + ": " + count + ", expected " + std::to_string(n));
  }
  // Each check opens its query: exactly its records, each saying why it matched.
  page.js(row("Rule violations") + ".querySelector('button.auditq').click()");
  if (page.value_json("#selq").at("violates_rule").t != 'b') fail("audit Query did not open its filter: " + page.value("#selq"));
  try { page.wait("__d.alone() === 's-ask'", 10000, "the audit check's query shown in Ask & query"); }
  catch (const Failure& f) { fail(std::string(f.what()) + ": showing " + page.js("__d.alone()").s); }
  page.expect("#selout", {"3 statement(s)", "We will set the cache TTL to 30 minutes for Checkout Service.", "Marcus is shipping a 10-minute Redis cache",
                          "matched: breaks \"Checkout Service must not exceed 300 ms.\" (possible: 10-minute", "breaks \"Do not cache past 15 minutes.\" (definite: 30 minutes",
                          "breaks \"Availability of Ledger DB must be at least 99.9%.\" (definite: 99.5%"});
  page.js(row("Stale dependencies") + ".querySelector('button.auditq').click()");
  page.expect("#selout", {"0 statement(s), 1 relation(s)", "Report Tool", "matched: depends on Legacy Billing, which is superseded"});
  page.fill("#f-client", "iOS");
  if (page.value_json("#selq").at("scope").at("client").s != "iOS") fail("form did not compose the client scope: " + page.value("#selq"));
  page.click("#selrun");
  page.expect("#selout", {"2 statement(s)", "Checkout Service does not use Redis on iOS clients.", "Billing App does not use Redis on iOS clients.", "matched: client iOS"});
  page.fill("#f-client", "");
  page.select("#f-polarity", "negative");
  page.click("#selrun");
  page.expect("#selout", {"Ledger DB no longer blocks Archive Job.", "no longer", "Archive Job does not depend on Payment Gateway."});
  page.select("#f-polarity", "");
  // Query: the form composes a select filter; Explain shows the proof of one statement.
  page.select("#f-conflict", "true");
  { J q = page.value_json("#selq"); if (q.at("has_conflict").t != 'b' || !q.at("has_conflict").d) fail("form did not compose the filter: " + page.value("#selq")); }
  page.click("#selrun");
  page.expect("#selout", {"5 statement(s)", "Error rate of Payment Gateway is 2% in EU.", "Error rate of Payment Gateway is 3%.", "Archive Job does not depend on Payment Gateway.",
                          "conflicts with \xE2\x80\x9C" "Error rate of Payment Gateway is 5% in US.\xE2\x80\x9D demo/sre (scope conditional, context difference); \xE2\x80\x9C" "Error rate of Payment Gateway is 3%.\xE2\x80\x9D demo/sre (scope overlap, open)",
                          "Load Test Report contradicts Metrics Pipeline.", "conflicts with \xE2\x80\x9CLoad Test Report contradicts Metrics Pipeline\xE2\x80\x9D demo/slo (asserted, open)", "matched: in open conflict"});
  page.click("#selout button.explain");
  page.expect("#explain", {"Why", "Proof", "conflict", "Error rate of Payment Gateway"});
  page.select("#f-conflict", "");
  page.fill("#f-entity", "Checkout Service");
  page.fill("#f-text", "latency");
  page.click("#selrun");
  page.expect("#selout", {"Latency of Checkout Service is now 250 ms.", "/0\\.\\d+ \xE2\x86\x92 0\\.\\d+/", "Latency of Checkout Svc is 450 ms.",
                          "superseded (update: 450 \xE2\x86\x92 250) by \xE2\x80\x9CLatency of Checkout Service is now 250 ms.\xE2\x80\x9D"});
  page.select("#f-superseded", "false");
  page.click("#selrun");
  page.expect("#selout", {"1 statement(s)", "Latency of Checkout Service is now 250 ms."});
  page.click("#selout button.explain");
  page.expect("#explain", {"Proof", "stated", "guardrail", "inherited"});
  // A source in its own context: shown in the analysis, and listed apart in the audit with its own query.
  page.fill("#ref", "roman");
  page.fill("#src", "Context: Roman history\nLedger DB capacity is 40 TB. Ledger DB depends on Mint.");
  page.click("#run");
  page.expect("#out", {"Context: roman history (reference, declared)"});
  page.click("#save");
  page.wait("/^Stored: the meaning program is now/.test(document.getElementById('status').textContent)", 30000, "the source stored");
  page.expect("#audit", {"Contexts", "roman history", "reference", "Ledger DB / Ledger DB (roman history)"});
  page.click("#audit button.ctxq[data-ctx=\"roman history\"]");
  page.click("#selrun");
  page.expect("#selout", {"Ledger DB capacity is 40 TB.", "matched: context roman history"});
  // Another corpus in its own workspace: left out of the main audit; the audit's workspace picker looks at it, then back.
  page.fill("#ref", "news/1");
  page.fill("#src", "Workspace: news\nDate: 2008-01-05\nLatency of Checkout Service is 900 ms.");
  page.click("#run");
  page.expect("#out", {"Workspace: news"});
  page.click("#save");
  page.wait("document.getElementById('wssel')", 30000, "the workspace picker");
  page.expect("#wsbar", {"news · 1 sources, 1 statements", "inference · 7 sources", "all workspaces"});
  page.select("#wssel", "news");
  page.wait("/1 statements, 0 relations, 1 entities in 1 sources/.test(document.getElementById('audit').textContent)", 30000, "the news workspace's audit");
  page.select("#wssel", "main");
  page.wait("!/in 1 sources/.test(document.getElementById('audit').textContent)", 30000, "the main audit");
  fineweb_test(page);  // the FineWeb-Edu sample, in a workspace of its own the same way
  const size_t long_bytes = fineweb_large_test(page);  // and two of the long documents, into the same workspace
  // The demo's inference stack, in its own workspace: budgets at risk, stale cached state, trade-off risks; healthy as a whole.
  page.select("#wssel", "inference");
  page.wait("/25 statements, 6 relations/.test(document.getElementById('audit').textContent)", 30000, "the inference workspace's audit");
  // One switcher for every view: the store lists the workspace's sources, the panels and the graph its entities.
  page.expect("#store", {"infer/budgets", "inference", "source(s) in other workspaces not shown"});
  if (page.text("#store").find("demo/arch") != std::string::npos) fail("#store lists main's sources in the inference workspace");
  if (page.text("#graph-ent").find("Ledger DB") != std::string::npos) fail("#graph-ent offers main's entities in the inference workspace");
  page.select("#graph-ent", "Llama Server");
  page.wait("document.querySelectorAll('#graph g.gn').length >= 5", 30000, "Llama Server's graph");
  page.expect("#graph", {"Chat API", "Trace Store", "Eval Pipeline"});
  page.expect("#audit", {"Healthy", "Budget risks (thin headroom, tail)", "Stale cached state", "Trade-off risks", "Unhealthy loops"});
  for (auto& [check, n] : std::vector<std::pair<std::string, int>>{{"Budget risks", 3}, {"Stale cached state", 2}, {"Trade-off risks", 2}, {"Unhealthy loops", 0}}) {
    const std::string count = page.js(row(check) + ".cells[1].textContent").s;
    if (atoi(count.c_str()) != n || count.empty()) fail("#audit " + check + ": " + count + ", expected " + std::to_string(n));
  }
  page.expect("#audit", {"tail risk", "low headroom", "Chat API reuses state from Llama Server", "holds while model version match", "competes with", "at risk"});
  page.js(row("Budget risks") + ".querySelector('button.auditq').click()");
  if (page.value_json("#selq").at("budget_risk").t != 'b') fail("budget risks Query did not open its filter: " + page.value("#selq"));
  page.expect("#selout", {"3 statement(s)", "p99 ", "The p99 TTFT of Llama Server is 230 ms.", "phase: prefill"});
  page.fill("#q", "Which cached state is still valid after the upgrade?");  // Ask, in the inference workspace
  page.click("#ask");
  page.expect("#ans", {"caches", "1 hit, 2 miss", "while the model version matches", "reproduced by caches"});
  page.fill("#q", "Does Router Model meet its quality bar?");
  page.click("#ask");
  page.expect("#ans", {"budgets", "1 at risk", "At risk (fidelity)", "reproduced by budgets"});
  page.select("#wssel", "main");
  page.wait("!/25 statements, 6 relations/.test(document.getElementById('audit').textContent)", 30000, "the main audit again");
  // A configuration diff: a changed key is an update naming the old value, a removed key a retraction.
  page.fill("#ref", "deploy/checkout.yaml");
  page.fill("#src", "--- a/checkout.yaml\n+++ b/checkout.yaml\n@@ -1,3 +1,2 @@\n service: Checkout Service\n-cache_ttl: 30m\n+cache_ttl: 10m\n-retries: 3\n");
  page.click("#run");
  page.expect("#out", {"Checkout Service cache ttl is now 10m.", "cache_ttl was 30m", "update", "Checkout Service retries is no longer 3.", "retraction", "Removed by the diff"});
  page.fill("#selq", "{\"kind\":\"nonsense\"}");
  page.click("#selrun");
  page.expect("#selout", {"unknown kind"});
  page.fill("#q", "What depends on Ledger DB?");
  page.click("#ask");
  page.expect("#ans", {"impact", "Payment Gateway", "Checkout Service", "Proof", "transitive", "reproduced by impact.report"});
  // A structured answer: its items, the query that reproduces it, opened in Query.
  page.fill("#q", "Who approved the proposal?");
  page.click("#ask");
  page.expect("#ans", {"actors", "Priya (approver)", "2 item(s)", "reproduced by select {\"actor_role\":\"approver\"}"});
  page.click("#askopen");
  if (page.value_json("#selq").at("actor_role").s != "approver") fail("Open in Query did not open the answer's filter: " + page.value("#selq"));
  page.expect("#selout", {"2 statement(s)", "The proposal was approved by Priya.", "Priya approved the PCI DSS scope for Billing App.", "matched: actor Priya (approver)"});
  // Every answer shows its compiled plan; a hypothesis is checked against the rules.
  page.fill("#q", "Can we cache guest risk scores for 30m?");
  page.click("#ask");
  page.expect("#ans", {"rule_check", "Compiled query plan", "routed by", "\"op\": \"rule_check\"", "Do not cache past 15 minutes."});
  // A one-click hypothesis: its own branch, then the preview groups what it resolves and introduces.
  page.click("#presets button.preset[data-i=\"1\"]");
  page.wait("/Resolved violations/.test(document.getElementById('cf-out').textContent)", 60000, "the preset's preview");
  page.expect("#cf-out", {"Test: lower the reviewed TTL to 10m", "test-cache-ttl-10m", "Clean: can merge.", "Introduced violations", "Resolved violations", "30 minutes (1800 s) breaks"});
  page.click("#presets button.preset[data-i=\"0\"]");
  page.wait("/raise cache TTL to 30m/.test(document.getElementById('cf-out').textContent)", 60000, "the second preset's preview");
  page.expect("#cf-out", {"Not clean.", "30-minute (1800 s) breaks"});
  page.click("#presets button.preset[data-i=\"4\"]");  // the inference stack: a p99 TTFT past its budget
  page.wait("/p99 TTFT of Llama Server at 270 ms/.test(document.getElementById('cf-out').textContent)", 60000, "the TTFT preset's preview");
  page.expect("#cf-out", {"Not clean.", "270 ms (0.27 s) breaks"});
  // The golden set: run in a reasoner of its own, every answer agrees with its hand-checked golden answer.
  page.click("#goldrun");
  page.wait("/answers agree/.test(document.getElementById('golden').textContent)", 60000, "the golden set");
  const int cases = page.count("#golden details.gcase");
  const std::string all = std::to_string(cases) + "/" + std::to_string(cases) + " answers agree with the golden set";
  page.expect("#golden", {all, "Extraction", "Impact", "Ask", "What does a change to Ledger DB affect?", "Why this answer:", "exactly", "Payment Gateway 0.6"});
  if (cases < 50 || page.count("#golden details.gcase[data-ok=\"false\"]")) fail("golden set: " + brief(page.text("#golden"), 300));
  page.check("#goldfail", true);
  page.expect("#golden", {"No failures."});
  page.check("#goldfail", false);
  // A case's question asked of the store above, and a select case opened in Query.
  const std::string ask_case = "__d.row('#golden details.gcase', 'Who approved the proposal?')";
  page.js(ask_case + ".querySelector('summary').click()");
  page.js(ask_case + ".querySelector('button.goldask').click()");
  if (page.value("#q") != "Who approved the proposal?") fail("Ask your store did not ask the case: " + page.value("#q"));
  page.expect("#ans", {"actors", "Priya (approver)"});
  const std::string sel_case = "__d.row('#golden details.gcase', '', 'button.goldsel')";
  page.js(sel_case + ".querySelector('summary').click()");
  page.js(sel_case + ".querySelector('button.goldsel').click()");
  page.wait("document.getElementById('selq').value !== '{}'", 10000, "Open in Query");
  if (std::regex_search(page.text("#selout"), std::regex("error|unknown"))) fail("Open in Query: " + page.text("#selout"));
  // A case about an entity shows it in the graph; an Inference case switches to its workspace; a counterfactual case runs its preset.
  const std::string graph_case = "__d.row('#golden details.gcase', 'neighbourhood')";
  page.js(graph_case + ".querySelector('summary').click()");
  page.js(graph_case + ".querySelector('button.goldgraph').click()");
  page.wait("document.getElementById('graph-ent').value === 'Ledger DB'", 10000, "the golden case's graph");
  const std::string inf_case = "__d.row('#golden details.gcase', 'Which cached state is still valid after the upgrade?')";
  page.js(inf_case + ".querySelector('summary').click()");
  page.js(inf_case + ".querySelector('button.goldask').click()");
  page.expect("#ans", {"caches", "1 hit, 2 miss"});
  if (page.value("#wssel") != "inference") fail("an Inference case did not switch to its workspace: " + page.value("#wssel"));
  const std::string cf_case = "__d.row('#golden details.gcase', 'APAC')";
  page.js(cf_case + ".querySelector('summary').click()");
  page.js(cf_case + ".querySelector('button.goldcf').click()");
  page.wait("/scope sre's error rate to APAC/.test(document.getElementById('cf-out').textContent)", 60000, "the golden case's preset");
  page.expect("#cf-out", {"Clean: can merge.", "Resolved violations"});
  if (page.value("#wssel") != "main") fail("a main case did not switch back to main: " + page.value("#wssel"));
  // The release, from the engine, in the header and the footer.
  if (page.text("#version") != std::string("v") + kReleaseVersion) fail("#version: " + page.text("#version"));
  page.expect("footer", {std::string(kReleaseVersion) + " (analyzer " + kAnalyzerVersion});
  // The synprog code map ships with the page: linked from the footer and the synaptic panel, served beside index.html.
  page.expect("footer", {"Code map"});
  if (page.js("document.getElementById('codemap-link').getAttribute('href')").s != "codemap.html") fail("#codemap-link does not point at codemap.html");
  {
    const std::string got = page.js("fetch('codemap.html').then(r => r.ok ? r.text() : 'HTTP ' + r.status).then(t => /<title>[^<]*code map/i.test(t) && /synaptic\\.cpp/.test(t) ? 'ok' : t.slice(0, 120))").s;
    if (got != "ok") fail("codemap.html: " + got);
  }
  // The rule / budget builder: a template worded and read as a bound, previewed on the workspace, tried on a branch, stored.
  page.select("#r-tpl", "error-rate");
  page.wait("/must stay below 4%/.test(document.getElementById('r-out').textContent)", 30000, "the rule builder's preview");
  page.expect("#r-out", {"Error rate of Payment Gateway must stay below 4%.", "rules/payment-gateway-error-rate", "Read as: error_rate < 4%",
                         "Breaks 1 statement(s) definitely; within the bound: 2.", "Error rate of Payment Gateway is 5% in US.", "Within the bound"});
  page.fill("#r-metric", "");
  page.wait("/Name the metric/.test(document.getElementById('r-out').textContent)", 10000, "the builder's issue for a missing metric");
  page.fill("#r-metric", "error rate");
  page.click("#r-try");
  page.wait("/rule-payment-gateway-error-rate/.test(document.getElementById('cf-out').textContent)", 60000, "the rule tried on a branch");
  page.expect("#cf-out", {"Error rate of Payment Gateway must stay below 4%.", "Not clean.", "Introduced violations"});
  page.select("#r-tpl", "ttft-budget");  // an inference template switches to its workspace
  page.wait("/200 ms with 10% headroom/.test(document.getElementById('r-out').textContent)", 30000, "the budget template");
  if (page.value("#wssel") != "inference") fail("the inference template did not switch workspace: " + page.value("#wssel"));
  page.expect("#r-out", {"Read as: ttft <= 200 ms", "a budget", "The p99 TTFT of Llama Server is 230 ms.", "Rules already on this", "250 ms with 20% headroom"});
  page.click("#r-add");
  page.wait("/Rule stored as rules\\/llama-server-p99-ttft/.test(document.getElementById('status').textContent)", 30000, "the rule stored");
  page.expect("#store", {"rules/llama-server-p99-ttft"});
  page.expect("#rules", {"The p99 TTFT budget for Llama Server is 200 ms with 10% headroom."});
  // The builder's rule as .syn: shown in its preview and followed in the .syn editor (the source it stores), checked on the knowledge.
  page.expect("#r-out", {"As .syn:", "budget p99_TTFT(\"Llama Server\") <= 200 ms headroom 10%", "rules/llama-server-p99-ttft.syn"});
  if (page.value("#syn-src") != "workspace inference\nbudget p99_TTFT(\"Llama Server\") <= 200 ms headroom 10%\n") fail(".syn editor: " + page.value("#syn-src"));
  page.click("#syn-check");
  page.wait("/bound\\(s\\)/.test(document.getElementById('syn-out').textContent)", 30000, "the builder's .syn checked");
  page.expect("#syn-out", {"Mergeable; 1 bound(s), 1 definite breach(es), 0 possible; 0 what-if(s)", "rules/llama-server-p99-ttft.syn", "in workspace inference",
                           "line 2 The p99 TTFT budget for Llama Server is 200 ms with 10% headroom."});
  // Written by hand: a line it cannot read is a problem at its line, and nothing is checked or stored.
  page.fill("#syn-src", "rule latency(svc) <= 3 ms\n");
  page.click("#syn-check");
  page.wait("/nothing was checked/.test(document.getElementById('syn-out').textContent)", 30000, "a .syn problem");
  page.expect("#syn-out", {"1 problem(s): nothing was checked.", "line 1: unknown entity svc"});
  if (!page.js("document.getElementById('syn-add').disabled").d) fail(".syn: Add to store is enabled for a program with a problem");
  // As it is typed (syn.edit, the language server's op): each line's reading and tier, the problem at its token, the caret's
  // hover and definition, completions (the knowledge's entities among them) that insert; live parity once it reads cleanly.
  page.fill("#syn-src", "program edit\nentity cs : service \"Checkout Service\"\nrule latency(cs) <= 300 ms\nrule latency(svc) <= 3 ms\n");
  page.wait("window.__synEdit && window.__synEdit.problems.length === 1 && window.__synEdit.lines === 4", 30000, "the live .syn view");
  {
    const J e = page.js("window.__synEdit");
    if (e.at("problems").a[0].s != "4:13-16 unknown entity svc: declare it (entity svc \"Name\") or write its name in quotes" || e.at("tiers").at("exact").d != 1 || e.at("ok").d)
      fail(".syn live view: " + jstr(e));
  }
  page.expect("#syn-lines", {"Latency of Checkout Service must not exceed 300 ms.", "exact", "unknown entity svc"});
  page.expect("#syn-sum", {"1 statement(s): 1 exact, 0 typed", "1 problem(s)"});
  if (page.count("#syn-lines li.bad u") != 1 || page.js("document.querySelector('#syn-lines li.bad u').textContent").s != "svc") fail(".syn live view: the problem's token is not marked");
  page.js("(() => { const t = document.getElementById('syn-src'); t.focus(); const i = t.value.indexOf('(cs)') + 2; t.setSelectionRange(i, i); t.dispatchEvent(new MouseEvent('click')); })()");
  page.wait("window.__synEdit && /entity/.test(window.__synEdit.hover || '')", 30000, "the hover at the caret");
  {
    const J e = page.js("window.__synEdit");
    if (e.at("hover").s.find("**entity** `cs` \"Checkout Service\" : service") != 0 || e.at("definition").at("line").d != 2 || e.at("definition").at("from").d != 7) fail(".syn hover: " + jstr(e));
  }
  page.expect("#syn-at", {"entity cs \"Checkout Service\" : service", "→ line 2"});
  page.click("#syn-def");
  page.wait("document.getElementById('syn-src').selectionStart === document.getElementById('syn-src').value.indexOf('cs :')", 30000, "go to the definition");
  page.fill("#syn-src", "program edit\nentity cs : service \"Checkout Service\"\nrule latency(");
  page.wait("window.__synEdit && (window.__synEdit.completions || []).includes('cs')", 30000, "completions at the caret");
  {
    const J e = page.js("window.__synEdit");
    bool ledger = false;
    for (const J& c : e.at("completions").a) ledger |= c.s == "\"Ledger DB\"";
    if (!ledger) fail(".syn completions name the knowledge's entities: " + jstr(e.at("completions")));
  }
  page.js("[...document.querySelectorAll('#syn-at [data-comp]')].find(b => b.textContent === 'cs').click()");
  page.wait("document.getElementById('syn-src').value.endsWith('rule latency(cs')", 30000, "a completion inserted");
  page.js("window.__synParity = null");
  page.fill("#syn-src", "rule latency(\"Checkout Service\") <= 300 ms\nask impact(\"Ledger DB\").*.entity\nexpect impact(\"Ledger DB\").*.entity has [\"Checkout Service\"]\n");
  page.wait("window.__synParity", 60000, "live parity");
  {
    const J s = page.js("window.__synParity");
    if (s.at("error").t == 's' || !s.at("agree").d || s.at("differ").d != 0 || s.at("compared").d != 4 || s.at("ran").a.size() != 2 || s.at("ran").a[1].s != "qpu" ||
        s.at("unavailable").a.size() != 1 || s.at("unavailable").a[0].s != "webgpu" || s.at("passed").d != 1)
      fail(".syn live parity: " + jstr(s));
  }
  printf("# syn live: syn.edit %.1f ms; parity (classical, qpu) %s ms\n", page.js("window.__synEdit.ms").d, jstr(page.js("window.__synParity.ms")).c_str());
  page.expect("#syn-parity", {"Parity", "the strategies agree", "4 line(s) compared", "webgpu: the GPU's decision tables are not installed", "Classical", "QPU", "WebGPU"});
  // src/reason.syn: its kernels and relations as the engine compiles them; a program that overrides the edge kernel, checked
  // under every strategy (the QPU runs the program's circuit; WebGPU's tables are the built-in kernels').
  page.click("#rs-lib");
  page.wait("window.__reasonSyn", 30000, "src/reason.syn's declarations");
  {
    const J r = page.js("window.__reasonSyn");
    std::string ks;
    for (const J& k : r.at("kernels").a) ks += (ks.empty() ? "" : " ") + k.s;
    if (ks != "pair/8/2 classify/12/3 status/4/2 edge/4/2 owner/3/2 delta/7/1 gate/6/1 bound/11/3 cf/8/2" || r.at("relations").a.size() != 13 || r.at("rules").d != 10)
      fail("src/reason.syn panel: " + jstr(r));
  }
  page.expect("#rs-list", {"components(depends)", "walkable"});
  page.click("#rs-check");
  page.wait("window.__reasonSynCheck", 60000, "a program's own edge kernel checked");
  {
    const J r = page.js("window.__reasonSynCheck");
    if (r.at("failed").d != 0 || r.at("passed").d != 1 || r.at("issues").d != 0 || jstr(r.at("overrides")) != "[\"kernel edge 2/16\"]" || !r.at("agree").d ||
        jstr(r.at("ran")) != "[\"classical\",\"qpu\"]" || jstr(r.at("unavailable")) != "[\"webgpu\"]")
      fail("src/reason.syn override check: " + jstr(r));
  }
  page.expect("#rs-out", {"src/reason.syn with 1 override(s)", "2 of 16 input patterns decide otherwise", "the strategies agree", "the program overrides kernel edge"});
  // Every one-click hypothesis as a whatif that edits a demo source, with the merge gate's verdict it expects: all hold.
  page.click("#syn-hyp");
  page.wait("/expects [0-9]+ passed/.test(document.getElementById('syn-out').textContent)", 60000, "the hypotheses as .syn");
  page.expect("#syn-out", {"7 what-if(s)", "expects 7 passed, 0 failed.", "cache-ttl-30m", "What-ifs", "Expects"});
  if (page.value("#syn-src").rfind("program hypotheses\n", 0) != 0) fail(".syn hypotheses: " + page.value("#syn-src").substr(0, 200));
  page.select("#wssel", "main");
  page.wait("!/25 statements/.test(document.getElementById('audit').textContent)", 30000, "back to main");
  // The store shows the branch's meaning program against the text it read (at most a thousandth of it, or 4 KiB), with no text;
  // its entities (wires, in the order the text first names them); what running it read off its geometry; and what this
  // session read.
  page.expect("#store", {"Meaning program of main", "of text read", "gate(s) kept", "maps its wires conformally", "It holds no words of the text and no reference to it",
                         "Entities, in the order the circuit first uses them", "Read in this session", "demo/arch"});
  {
    const J p = page.js("window.__store.program");
    if (p.at("format").d != 12 || p.at("profile").s != "synaptic-sketch" || p.at("bytes").d > std::max(p.at("text_bytes").d / 1000, 4096.0) || p.at("text_bytes").d < (double)long_bytes ||
        p.at("facts").d < 1 || p.at("entities").d < 1 || p.at("documents").d < 1 || p.at("sources").t != 'n' || p.at("conformal_failed").d != 0 || p.at("complete").t != 'b')
      fail("the store's meaning program: " + jstr(p));
    printf("# store: the meaning program is %.0f B for %.0f B of text read (%.0f documents, %.0f parts): %.0f facts, %.0f entities\n", p.at("bytes").d, p.at("text_bytes").d,
           p.at("documents").d, p.at("parts").d, p.at("facts").d, p.at("entities").d);
  }
  // Performance diagnostics: the runtime (isolation, build, workers, SIMD) and per-kernel timings; the scale stress preset.
  page.expect("#diag", {"Cross-origin isolated", "Build", "SIMD", "wasm-simd128", "ingest / parse", "guardrail walk", "conflict scan", "rule check", "audit", "multi-hop walk"});
  page.click("#stress");
  page.wait("/dependency cycles/.test(document.getElementById('stressout').textContent)", 120000, "the stress test");
  page.expect("#stressout", {"90 walks of up to 10 hops reached 900", "30 dependency cycles", "conflict scan", "multi-hop walk"});
  page.expect("#benchnote", {"1020 entities", "5873 statements"});
  // The runtime counters: kernels as fused launches whose chunks the caller and the helper actors claim (with workers, some
  // launches; every chunk run is counted once, by the caller or a helper).
  page.expect("#perf", {"fused kernel launches", "claimed by helper actors", "helper actors scheduled"});
  {
    const J p = page.js("window.__perf");
    if (p.t != 'o' || (p.at("chunks").d < p.at("caller_chunks").d || (p.at("workers").d > 0 && p.at("launches").d < 1))) fail("perf counters: " + jstr(p));
  }
  // The meaning program (src/sketch.cpp, src/store.cpp): downloaded as stored, verified, read without storing it, imported back
  // (nothing added) and a damaged copy refused; its circuits; the store holds only .synprog files. Then the Store panel: ask,
  // how two entities connect, what a change reaches, conflicts and rule breaks, verify and the circuits; and a program opened
  // in the QPU section without storing it.
  page.js("window.__progResult = null; __progCheck().then(r => window.__progResult = r, e => window.__progResult = {error: e.message})");
  page.wait("window.__progResult", 120000, "the meaning program check");
  {
    const J m = page.js("window.__progResult");
    auto yes = [&](const char* k) { return m.at(k).t == 'b' && m.at(k).d; };
    bool only = m.at("files").t == 'a' && !m.at("files").a.empty();
    for (const J& f : m.at("files").a) only = only && f.s.size() > 8 && f.s.compare(f.s.size() - 8, 8, ".synprog") == 0;
    const std::vector<std::pair<const char*, bool>> checks = {
        {"no error", m.at("error").t == 'n'}, {"verified", yes("verified")}, {"digest", yes("digest")}, {"read verified", yes("readVerified")},
        {"damaged refused", m.at("damaged").s.size() > 0}, {"imported back unchanged", yes("unchanged")}, {"same program", yes("same")},
        {"circuits", m.at("circuits").d == m.at("facts").d && m.at("facts").d > 0}, {"qubits", m.at("qubits").d == m.at("entities").d && m.at("entities").d > 0},
        {"at most a thousandth or 4 KiB", m.at("bytes").d <= std::max(m.at("text_bytes").d / 1000, 4096.0)}, {"only .synprog files", only}};
    std::string bad;
    for (auto& [name, ok] : checks) if (!ok) bad += std::string(bad.empty() ? "" : ", ") + name;
    if (!bad.empty()) fail("the meaning program (" + bad + "): " + jstr(m));
    printf("# program: %.0f B, %.0f gates over %.0f entity wires; verified, read back, a damaged copy refused; the store holds %s\n",
           m.at("bytes").d, m.at("facts").d, m.at("entities").d, jstr(m.at("files")).c_str());
  }
  // Ask the first entity the text names (its row's Ask button), how it connects to the first entity it is related to, and what
  // a change to it reaches.
  const std::string top = page.js("document.querySelector('#store button.stask').dataset.e").s;
  page.click("#store button.stask");
  page.wait("window.__storeAsk", 30000, "asking the meaning program");
  std::string near;
  {
    const J a = page.js("window.__storeAsk");
    if (!a.at("found").d || a.at("entity").s != top || a.at("facts").a.empty() || a.at("where").t != 'a' || a.at("what").t != 'a' || a.at("related").a.empty())
      fail("ask the meaning program: " + jstr(a));
    near = a.at("related").a[0].at("entity").s;
  }
  page.expect("#st-out", {top, "fact(s)", "read off the conformal geometry", "no text order", "a stored gate"});
  page.fill("#st-to", near);
  page.click("#st-path-btn");
  page.wait("window.__storePath", 30000, "how two entities connect");
  if (!page.js("window.__storePath.found").d || page.js("window.__storePath.hops").d != 1) fail("path in the meaning program: " + jstr(page.js("window.__storePath")));
  page.expect("#st-out", {top, near, "1 hop(s)"});
  page.click("#st-impact-btn");
  page.wait("window.__storeImpact", 30000, "what a change reaches");
  if (page.js("window.__storeImpact.entity").s != top || page.js("window.__storeImpact.max_hops").d != 5 || page.js("window.__storeImpact.nodes").t != 'a')
    fail("impact in the meaning program: " + jstr(page.js("window.__storeImpact")));
  page.expect("#st-out", {top, page.js("window.__storeImpact.reached").d > 0 ? "reaches" : "Nothing in the program depends on"});
  page.click("#st-find-btn");
  page.wait("window.__storeFindings", 30000, "conflicts and rule breaks");
  if (page.js("window.__storeFindings.conflicts").t != 'a' || page.js("window.__storeFindings.rule_violations.violations").t != 'a')
    fail("findings in the meaning program: " + jstr(page.js("window.__storeFindings")));
  page.expect("#st-out", {"Conflicts (", "Rule breaks ("});
  page.click("#st-verify");
  page.wait("window.__storeVerify", 30000, "verifying the meaning program");
  page.expect("#st-out", {"Verified", "digest", "previous"});
  page.click("#st-disasm");
  page.wait("/WIRE e0/.test(document.getElementById('st-out').textContent)", 30000, "the program's circuits");
  page.expect("#st-out", {"synaptic-sketch (format 12)", "WIRE e0", "GEOMETRY g0 located_in", "conformal geometry"});
  if (page.js("/SOURCE |sha1 |ingest chain/.test(document.getElementById('st-out').textContent)").d) fail("the program's circuits name a source");
  // A program opened in the QPU section (a file input fed the bytes): verified, shown, not stored.
  page.js("(async () => { const b = await __progExport(), dt = new DataTransfer(); dt.items.add(new File([b], 'opened.synprog')); "
          "const i = document.getElementById('prog-open'); i.files = dt.files; i.dispatchEvent(new Event('change')); })()");
  page.wait("/Verified|Refused/.test(document.getElementById('prog-out').textContent)", 30000, "the opened program");
  page.expect("#prog-out", {"Verified", "opened.synprog", "of text read", "WIRE e0", "GEOMETRY g0", " f0 "});
  // QPU without WebGPU (this browser runs with --disable-gpu: navigator.gpu has no adapter): the CPU fallback, with its reason.
  page.wait("window.__gpu", 30000, "the WebGPU probe");
  if (page.js("window.__gpu.backend").s != "cpu-fallback") fail("QPU backend without a GPU: " + page.js("JSON.stringify(window.__gpu)").s);
  page.expect("#qpu-diag", {"cpu-fallback", "no WebGPU adapter", "Cross-origin isolated", "SIMD"});
  // And without navigator.gpu at all (a browser without WebGPU): the same fallback, saying so.
  const std::string absent = page.js("(async () => { const d = Object.getOwnPropertyDescriptor(Navigator.prototype, 'gpu'); "
                                     "Object.defineProperty(Navigator.prototype, 'gpu', { get: () => undefined, configurable: true }); "
                                     "try { const r = await (await import('./qpu.js')).openGPU(); return r.backend + '|' + r.reason; } "
                                     "finally { if (d) Object.defineProperty(Navigator.prototype, 'gpu', d); } })()").s;
  if (absent.find("cpu-fallback|navigator.gpu is not available") != 0) fail("QPU without navigator.gpu: " + absent);
  page.click("#qpu-run");
  page.wait("window.__qpu", 180000, "the QPU benchmark");
  {
    const J q = page.js("window.__qpu");
    if (q.at("error").t == 's') fail("QPU benchmark: " + q.at("error").s);
    const J& rows = q.at("rows");
    if (rows.a.size() != 5) fail("QPU benchmark rows: " + std::to_string(rows.a.size()));
    for (const J& r : rows.a) {
      const J& c = r.at("cpu");
      if (!c.at("pass").at("f64").d || !c.at("pass").at("f32").d || !c.at("exact_params_intact").d || c.at("fused_steps").d >= c.at("raw_gates").d)
        fail("QPU run out of tolerance or unfused: " + jstr(c));
    }
  }
  page.expect("#qpu-out", {"pow2 phase", "pow2 scale", "program", "Fusion ratio", "max_abs_err f64", "(emulated)", "Exact parameters intact in every run: yes"});
  page.expect("#qpu-note", {"5 circuits on the CPU (cpu-fallback)", "all within tolerance"});
  // Reasoning in the QPU space: every pass answers as the classical reasoner, tables decode exactly, findings are stated by the
  // circuits of the store's meaning program.
  page.click("#qr-run");
  page.wait("window.__qreason", 180000, "QPU reasoning");
  {
    const J q = page.js("window.__qreason");
    if (q.at("error").t == 's') fail("QPU reasoning: " + q.at("error").s);
    if (q.at("backend").s != "cpu-fallback" || !q.at("parity").at("all").d || !q.at("tables_exact").d || !q.at("batches_exact").d || !q.at("guard").d || !q.at("paths").d ||
        q.at("kernels").d != 9)
      fail("QPU reasoning: " + jstr(q));
    // Every circuit cited is verified. A side the meaning program holds no circuit for names no entity (the program holds facts
    // about entities), or, when the program left gates out to stay within 1/1000 of the text (complete: false), is one of
    // those. A program that left nothing out holds every other side, and at least one is cited.
    const J pr = page.js("window.__store.program");
    const bool whole = pr.at("complete").t == 'b' && pr.at("complete").d != 0;
    const J& pv = q.at("provenance");
    if (pv.at("verified").d != pv.at("linked").d || (whole && (!pv.at("held_verified").d || pv.at("linked").d < 1)))
      fail("QPU reasoning: citations (program complete " + jstr(pr.at("complete")) + "): " + jstr(q));
    for (auto& x : q.at("unlinked").a) {
      const std::string why = x.at("unheld").t == 's' ? x.at("unheld").s : "";
      if (why.rfind("names no entity", 0) != 0 && (whole || why.rfind("left out of main's program", 0) != 0))
        fail("QPU reasoning: a cited side is not the program's: " + jstr(x));
    }
    page.expect("#qr-out", {"cpu-fallback", "Supersession", "Counterfactuals", "Fused steps", "max_abs_err f64", "Findings cited to their sources"});
    if (pv.at("linked").d >= 1) {
      page.expect("#qr-out", {"of the meaning program of main"});
      if (page.js("/source SHA-1|sha1 /.test(document.getElementById('qr-out').textContent)").d) fail("QPU reasoning: a citation of the program names a source SHA-1");
    }
    else page.expect("#qr-out", {"left out of main's program"});
    printf("# qpu reasoning: %.0f sides cited, %.0f circuits of main's program (all verified), %.0f name no entity, %zu not held (program complete %s)\n",
           pv.at("cited").d, pv.at("linked").d, pv.at("no_entity").d, q.at("unlinked").a.size(), jstr(pr.at("complete")).c_str());
  }
  if (page.js("document.getElementById('qr-out').textContent.includes('undefined')").d) fail("QPU reasoning: a citation field is undefined");
  page.expect("#qr-note", {"10 passes on cpu-fallback", "same answers, within tolerance"});
  // The pipeline on the CPU fallback: one plan, the classical reasoner's flags on every statement, findings read back from the masks.
  page.click("#qp-run");
  page.wait("window.__qpipe", 180000, "QPU pipeline");
  {
    const J q = page.js("window.__qpipe");
    if (q.at("error").t == 's') fail("QPU pipeline: " + q.at("error").s);
    if (q.at("backend").s != "cpu-fallback" || !q.at("parity").d || !q.at("classical").d || !q.at("decisions").d || !q.at("hash").d || q.at("plan").at("uploads").d != 1 ||
        q.at("plan").at("readbacks").d != 1 || q.at("plan").at("mid_pipeline_host_syncs").d != 0 || !q.at("provenance").at("all_verified").d || q.at("masks").at("active").d < 1 || q.at("lifecycle").t != 'b' || !q.at("lifecycle").d)
      fail("QPU pipeline: " + jstr(q));
  }
  page.expect("#qp-out", {"cpu-fallback", "dispatches", "reasoning_mask", "Parity: classical", "What if", "Conflict lifecycle across commits", "Latency of Checkout Service is 200 ms.", "Findings, decoded from the masks",
                          "recommended backend"});
  if (page.js("document.getElementById('qp-out').textContent.includes('undefined')").d) fail("QPU pipeline: a field is undefined");
  page.expect("#qp-note", {"on cpu-fallback", "identical masks, within tolerance"});
  // Adaptive parameters: the same masks on fewer amplitudes, each decision traced to its register.
  page.js("window.__qpipe = null; document.getElementById('qp-adaptive').checked = true");
  page.click("#qp-run");
  page.wait("window.__qpipe", 180000, "QPU pipeline (adaptive)");
  {
    const J q = page.js("window.__qpipe");
    const J& a = q.at("adaptive");
    if (q.at("error").t == 's' || !q.at("parity").d || !q.at("classical").d || a.t != 'o' || !a.at("enabled").d || a.at("lanes").d < 1 ||
        a.at("amplitudes").at("adaptive").d > a.at("amplitudes").at("fixed").d || a.at("trace_count").d < 2 * a.at("lanes").d || a.at("traces").a.empty())
      fail("QPU pipeline (adaptive): " + jstr(q));
  }
  page.expect("#qp-out", {"Adaptive parameters", "register widths n_eff", "traces, digest", "resolution", "far from every boundary"});
  page.js("document.getElementById('qp-adaptive').checked = false");
  engine_test(page);
  menu_test(page);
  // Ingest into the store: a document streamed part by part (parts of at most 512 bytes, the program written every KiB of text):
  // each part analysed, its facts added to the branch's meaning program and let go. The program grows by exactly the text read
  // and stays within a thousandth of it, or 4 KiB; at most two parts' text and the one being read are held at once.
  {
    const double before = page.js("window.__store.program.text_bytes").d;
    const std::string go = "window.__ingestDone = null; { let t = ''; for (let i = 0; i < 40; i++) t += 'Part ' + i + '. Ingest Service depends on Ledger DB. "
                           "Latency of Ingest Service must not exceed 300 ms.\\n\\n'; window.__ingestText = t.length; __ingest([{ref: 'notes/ingest.txt', source: new Blob([t]).stream()}], "
                           "{maxSegment: 512, batch: 2, commitBytes: 1024}).then(r => window.__ingestDone = r || {error: document.getElementById('ingest-out').textContent}); }";
    page.js(go);
    page.wait("window.__ingestDone", 120000, "the ingest");
    const J r = page.js("window.__ingestDone");
    const double text = page.js("window.__ingestText").d, parts = r.at("parts").d;
    const J& p = r.at("program");
    if (r.at("error").t != 'n' || r.at("documents").d != 1 || parts < 5 || r.at("bytes").d != text || r.at("commits").d < 2 || r.at("peak_held").d > (2 + 2) * 512 ||
        p.at("text_bytes").d != before + text || p.at("bytes").d > std::max(p.at("text_bytes").d / 1000, 4096.0) || p.at("previous").s == std::string(64, '0'))
      fail("ingest: " + jstr(r));
    page.expect("#ingest-out", {"Ingested 1 document", "part(s)", "version(s) of the program written", "The meaning program of main is now", "Ask it in"});
    printf("# ingest: %.0f B of text in %.0f parts (at most %.0f B held), %.0f versions of the program written; it is now %.0f B for %.0f B of text read\n",
           text, parts, r.at("peak_held").d, r.at("commits").d, p.at("bytes").d, p.at("text_bytes").d);
  }
  // The store outlives the page: reloaded, it opens the same files (on disk in OPFS when the page is cross-origin isolated and so
  // threaded, else in IndexedDB) and shows the same meaning program. This session's reasoner starts empty: it keeps nothing.
  {
    const bool iso = page.js("crossOriginIsolated").d != 0;
    const std::string where = iso ? "on disk in this browser (OPFS)" : "IndexedDB";
    const J before = page.js("window.__store.program");
    page.go(url);
    page.wait_engine("document.body.dataset.engine === 'ready'");
    page.wait("window.__store && window.__store.program", 60000, "the stored program after a reload");
    const J after = page.js("window.__store.program");
    if (after.at("digest").s != before.at("digest").s || after.at("text_bytes").d != before.at("text_bytes").d) fail("after a reload: " + jstr(after) + " | before: " + jstr(before));
    page.expect("#store", {where, "Meaning program of main"});
    page.expect("#diag", {"Storage", where});
    if (!page.js("document.getElementById('storage').hidden").d) fail("the page shows a storage note: " + page.text("#storage"));
    if (!page.js("document.getElementById('oldstore').hidden").d) fail("the page shows the old store notice");
    printf("# storage: %s; the store outlives a reload\n", where.c_str());
  }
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
  // Space: the store's size shows under its listing (store.space), and an ingest stops, as Stop does, before the browser's storage
  // runs out: with a reserve larger than any disk it stops after its first piece and says why; what came before is stored.
  {
    page.wait("window.__space && window.__space.usage > 0", 60000, "the store's size");
    const J sp = page.js("window.__space");
    if (sp.at("quota").d < sp.at("usage").d || sp.at("persisted").t == 'n') fail("space: " + jstr(sp));
    page.expect("#space", {"Storage: the store takes", "more"});
    page.js("window.__ingestDone = null; __ingest([{ref: 'notes/space.txt', source: ['Space Service depends on Ledger DB.\\n'.repeat(50), "
            "'Space Service must not exceed 300 ms.\\n'.repeat(50), 'Space Service is owned by Team Ops.\\n'.repeat(50)]}], "
            "{maxSegment: 512, commitBytes: 1024, reserve: 1e18}).then(r => window.__ingestDone = r || {stopped: document.getElementById('ingest-out').textContent})");
    page.wait("window.__ingestDone", 120000, "the ingest stopped for space");
    const J st = page.js("window.__ingestDone");
    if (st.at("stopped").t != 's' || st.at("stopped").s.find("Stopped before this browser's storage ran out") == std::string::npos) fail("ingest stopped for space: " + jstr(st));
    printf("# space: the store takes %.1f MB of %.0f MB allowed; an ingest stops before space runs out\n", sp.at("usage").d / 1e6, sp.at("quota").d / 1e6);
  }
  if (!br.errors.empty()) fail("page errors: " + br.errors[0]);
  page.close();

  // A wrong golden answer is shown as a disagreement: what the golden answer wanted that is missing, and what is extra. The page
  // is intercepted on its way in (the network, not the service worker) and its golden results pass through the fault above.
  Page bad(br);
  bool faulted = false;
  br.call("Network.enable", "{}", bad.session);
  br.call("Network.setBypassServiceWorker", "{\"bypass\":true}", bad.session);
  br.call("Fetch.enable", "{\"patterns\":[{\"urlPattern\":\"*\",\"resourceType\":\"Document\",\"requestStage\":\"Response\"}]}", bad.session);
  auto prev = br.on_event;
  br.on_event = [&](const J& m) {
    if (m.at("method").s == "Fetch.requestPaused" && m.at("sessionId").s == bad.session) {
      const J& p = m.at("params");
      const std::string id = jquote(p.at("requestId").s);
      J body = br.call("Fetch.getResponseBody", "{\"requestId\":" + id + "}", bad.session);
      std::string html = body.at("base64Encoded").d ? b64dec(body.at("body").s) : body.at("body").s;
      const std::string call = "reason('golden')";
      size_t at = html.find(call), head = html.find("<head>");
      if (at != std::string::npos && html.find(call, at + 1) == std::string::npos && head != std::string::npos) {
        html.replace(at, call.size(), "__goldenFault(" + call + ")");
        html.insert(head + 6, FAULT);
        faulted = true;
      }
      std::string headers = "[";
      for (auto& h : p.at("responseHeaders").a) {
        std::string n = h.at("name").s, l = n;
        std::transform(l.begin(), l.end(), l.begin(), ::tolower);
        if (l == "content-length" || l == "content-encoding") continue;
        headers += (headers.size() > 1 ? "," : "") + std::string("{\"name\":") + jquote(n) + ",\"value\":" + jquote(h.at("value").s) + "}";
      }
      const int code = p.at("responseStatusCode").t == 'd' ? (int)p.at("responseStatusCode").d : 200;
      br.send("Fetch.fulfillRequest", "{\"requestId\":" + id + ",\"responseCode\":" + std::to_string(code) + ",\"responseHeaders\":" + headers + "],\"body\":" + jquote(b64enc(html)) + "}", bad.session);
    }
    if (prev) prev(m);
  };
  bad.go(url);
  bad.wait_engine("document.body.dataset.engine === 'ready'");
  if (!faulted) fail("the page no longer calls reason('golden') once in a <head>ed document: the fault was not injected");
  bad.click("#goldrun");
  bad.wait("/answers agree/.test(document.getElementById('golden').textContent)", 60000, "the golden set");
  bad.check("#goldfail", true);
  const std::string failed = bad.text("#golden");
  for (const std::string& w : std::vector<std::string>{std::to_string(cases - 1) + "/" + std::to_string(cases) + " answers agree with the golden set", std::string("What does a change to Ledger DB affect?"),
                              std::string("missing: Retention Policy"), std::string("extra: Archive Job"), std::string("\xE2\x9C\x97")})
    if (failed.find(w) == std::string::npos) fail("golden mismatch lacks " + w + ": " + brief(failed, 600));
  if (bad.count("#golden details.gcase") != 1) fail("failures only shows more than the failing case");
  br.on_event = prev;
  bad.close();
  if (!br.errors.empty()) fail("page errors: " + br.errors[0]);
  printf("page e2e passed\n");
}

// WebGPU parity: in a browser with WebGPU (SwiftShader when there is no GPU), the QPU benchmark runs every circuit on the GPU,
// unfused and fused, and each result must match the CPU's f64 reference within the f32 tolerance (1e-5), the page starting
// with no error. Where this Chromium offers no adapter the check is reported as skipped (MEANING_REQUIRE_WEBGPU=1 fails it).
// The engine mode (Reasoning, Ask & query, What if): Parity answers byte for byte as the classical reasoner, with one upload
// and one readback per plan; QPU Space selects over the device's masks; every hypothesis runs in one plan. Back to Classical.
void engine_test(Page& page) {
  auto status = [&](const char* view, const char* mode) {
    page.wait(std::string("window.__engine.") + view + " && window.__engine." + view + ".mode === '" + mode + "'", 120000, std::string("the engine status of ") + view);
    return page.js(std::string("window.__engine.") + view);
  };
  auto verified = [&](const J& s, const char* what) {
    const J& p = s.at("pipeline");
    if (s.at("error").t == 's' || !s.at("match").d || p.at("uploads_per_plan").d != 1 || p.at("readbacks_per_plan").d != 1 || p.at("per_pass_readbacks").d != 0 ||
        p.at("mid_pipeline_host_syncs").d != 0 || !p.at("masks_identical").d || !p.at("decisions_exact").d || !p.at("lifecycle_identical").d || !p.at("gates_agree").d ||
        s.at("backend").s != "cpu-fallback")
      fail(std::string("engine ") + what + ": " + jstr(s));
  };
  page.js("window.__setEngine('parity')");
  {
    const J s = status("reason", "parity");
    verified(s, "reasoning (parity)");
    if (!s.at("byte_for_byte").d || s.at("compared").d < 8 || s.at("identical").d != s.at("compared").d || !s.at("citations").at("identical").d || s.at("pipeline").at("plans").d != 1)
      fail("engine reasoning (parity): " + jstr(s));
  }
  page.expect("#s-reason .engstat", {"parity", "cpu-fallback", "byte for byte", "1 upload, 1 readback, 0 per pass", "verified"});
  page.js("document.getElementById('q').value = 'What depends on Ledger DB?'; document.getElementById('ask').click()");
  page.wait("window.__engine.ask && window.__engine.ask.per_op && window.__engine.ask.per_op.some(o => o.op === 'ask')", 60000, "Ask in parity");
  {
    const J s = page.js("window.__engine.ask");
    verified(s, "ask (parity)");
    if (!s.at("byte_for_byte").d) fail("engine ask (parity): " + jstr(s));
  }
  // QPU Space: a select's reach walk and confidence threshold read off the device's masks.
  page.js("window.__setEngine('qpu')");
  status("reason", "qpu");
  page.js("document.getElementById('selq').value = JSON.stringify({ reachable_from: { entity: 'Ledger DB', direction: 'in', max_hops: 3 }, effective_confidence_below: 0.9 }); "
          "document.getElementById('selrun').click()");
  page.wait("window.__engine.ask.mode === 'qpu' && window.__engine.ask.per_op.some(o => o.op === 'select' && o.masked)", 60000, "a select on the masks");
  {
    const J s = page.js("window.__engine.ask");
    verified(s, "select (qpu)");
    if (s.at("masked").at("reach_walks").d < 1 || s.at("masked").at("below_device").d < 1) fail("engine select (qpu): not on the masks: " + jstr(s));
  }
  page.expect("#selout", {"statement(s)", "reachable from Ledger DB"});
  page.expect("#s-ask .engstat", {"QPU space", "masks", "verified"});
  // Every hypothesis in one plan, in parity.
  page.js("window.__setEngine('parity')");
  status("reason", "parity");
  page.click("#cf-all");
  page.wait("/hypotheses/.test(document.getElementById('cf-out').textContent) && window.__engine.cf && window.__engine.cf.mode === 'parity'", 120000, "every hypothesis at once");
  {
    const J s = page.js("window.__engine.cf");
    verified(s, "every hypothesis (parity)");
    const double n = page.js("document.querySelectorAll('#presets button.preset').length").d;
    if (!s.at("byte_for_byte").d || s.at("pipeline").at("plans").d != 1 || s.at("pipeline").at("branches").d != n || s.at("branches").a.size() != (size_t)n) fail("engine hypotheses (parity): " + jstr(s));
  }
  page.expect("#cf-out", {"in one plan", "1 upload, 1 readback", "blocked", "clean"});
  // Adaptive parameters in a session: the same bytes on fewer amplitudes, traced.
  page.js("window.__engine.reason = null; window.__setEngine('parity', true)");
  {
    const J s = status("reason", "parity");
    verified(s, "reasoning (parity, adaptive)");
    const J& a = s.at("adaptive");
    if (!s.at("byte_for_byte").d || a.t != 'o' || a.at("lanes").d < 1 || a.at("amplitudes").at("adaptive").d > a.at("amplitudes").at("fixed").d || a.at("traces").d < 1)
      fail("engine reasoning (parity, adaptive): " + jstr(s));
  }
  page.expect("#s-reason .engstat", {"Adaptive parameters", "coarse", "traces"});
  page.js("window.__setEngine('classical', false)");
  status("reason", "classical");
  printf("engine modes: parity, QPU space and every hypothesis in one plan verified\n");
}

void gpu_test(Browser& br, const std::string& url) {
  Page page(br);
  page.go(url);
  page.wait_engine();
  page.wait("window.__gpu", 30000, "the WebGPU probe");
  const J g = page.js("window.__gpu");
  if (g.at("backend").s != "webgpu") {
    const char* req = getenv("MEANING_REQUIRE_WEBGPU");
    if (req && *req == '1') fail("no WebGPU: " + g.at("reason").s);
    printf("# webgpu: not available in this Chromium (%s): parity not checked\n", g.at("reason").s.c_str());
    page.close();
    return;
  }
  const J& a = g.at("adapter");
  printf("# webgpu: adapter %s %s%s\n", a.at("vendor").s.c_str(), a.at("architecture").s.c_str(), a.at("fallback").d ? " (fallback)" : "");
  page.expect("#qpu-diag", {"webgpu", "Cross-origin isolated"});
  page.click("#qpu-run");
  page.wait("window.__qpu", 300000, "the QPU benchmark on WebGPU");
  const J q = page.js("window.__qpu");
  if (q.at("error").t == 's') fail("QPU on WebGPU: " + q.at("error").s);
  for (const J& r : q.at("rows").a) {
    const J &gf = r.at("gpu"), &gu = r.at("gpuUnfused"), &c = r.at("cpu");
    if (gf.t != 'o' || gu.t != 'o') fail("no GPU result: " + jstr(r));
    for (const J* x : {&gf, &gu})
      if (x->at("pass").t != 'b' || !x->at("pass").d || x->at("max_abs_err").at("vs_reference").d > 1e-5) fail("GPU out of tolerance: " + jstr(*x));
    printf("#   %-14s batch %2.0f: %3.0f gates, %3.0f fused / %3.0f unfused steps; GPU fused %.2f ms, unfused %.2f ms; CPU fused %.2f ms; GPU max_abs_err %.1e (vs f32 emulation %.1e)\n",
           c.at("circuit").s.c_str(), c.at("batch").d, c.at("raw_gates").d, gf.at("steps").d, gu.at("steps").d, gf.at("ms").d, gu.at("ms").d, c.at("ms").at("fused").d,
           gf.at("max_abs_err").at("vs_reference").d, gf.at("max_abs_err").at("vs_f32_emulation").d);
  }
  page.expect("#qpu-out", {"GPU fused ms", "(GPU)"});
  page.expect("#qpu-note", {"5 circuits on WebGPU and the CPU", "all within tolerance"});
  // Reasoning on the GPU: each kernel's table and the live batches run in WGSL, checked and installed; then every pass reads the GPU's tables.
  page.click("#qr-run");
  page.wait("window.__qreason", 300000, "QPU reasoning on WebGPU");
  {
    const J q = page.js("window.__qreason");
    if (q.at("error").t == 's') fail("QPU reasoning on WebGPU: " + q.at("error").s);
    for (const J& c : q.at("gpu").a)
      if (!c.at("pass").d || c.at("reason").at("mismatches").d > 0 || (c.at("reason").at("installed").t == 'b' && !c.at("reason").at("installed").d)) fail("QPU reasoning kernel on WebGPU: " + jstr(c));
    if (q.at("backend").s != "webgpu" || !q.at("parity").at("all").d) fail("QPU reasoning on WebGPU: " + jstr(q));
    printf("#   reasoning: %zu GPU kernel runs checked; parity %.0f/%.0f passes on the GPU's tables\n", q.at("gpu").a.size(), q.at("parity").at("passes_agree").d, q.at("parity").at("passes").d);
  }
  page.expect("#qr-note", {"10 passes on webgpu", "same answers, within tolerance"});
  // The pipeline on the GPU: one upload, one submit, one readback; identical masks and work words to the CPU fallback's run of
  // the same bytes; a resident re-run uploads nothing; verify mode's amplitudes and the fusion check within 1e-5. Over the demo,
  // so the plan carries the whole program: every statement's lanes, the what-if and the conflict lifecycle across commits.
  page.click("#demo");
  page.wait("document.getElementById('status').textContent === 'Demo sources stored.'", 60000, "the demo sources (WebGPU)");
  page.click("#qp-run");
  page.wait("window.__qpipe", 300000, "QPU pipeline on WebGPU");
  {
    const J q = page.js("window.__qpipe");
    if (q.at("error").t == 's') fail("QPU pipeline on WebGPU: " + q.at("error").s);
    const J& g = q.at("gpu");
    if (q.at("backend").s != "webgpu" || !q.at("parity").d || !q.at("classical").d || !q.at("hash").d || g.t != 'o' || !g.at("cpu_identical").d || g.at("words_differ").d != 0 ||
        g.at("uploads").d != 1 || g.at("readbacks").d != 1 || g.at("submits").d != 1 || g.at("map_async").d != 1 || !g.at("resident").at("hit").d || g.at("resident").at("uploads").d != 0 ||
        g.at("resident").at("readbacks").d != 1 || !g.at("resident").at("identical").d || !g.at("verify").at("fusion").d || !(g.at("verify").at("amps").d <= 1e-5) || !g.at("verify").at("identical").d ||
        q.at("plan").at("statements").d < 40 || q.at("plan").at("compute_passes").d != 4 || q.at("lifecycle").t != 'b' || !q.at("lifecycle").d || !q.at("decisions").d)
      fail("QPU pipeline on WebGPU: " + jstr(q));
    for (const J& x : g.at("sweep").a) if (!x.at("exact").d) fail("QPU pipeline sweep on WebGPU: " + jstr(x));
    printf("#   pipeline: %.0f statements, %.0f dispatches in %.0f compute passes, 1 upload, 1 readback; masks, rows and lifecycle identical to the CPU fallback; resident re-run uploads %.0f; GPU amplitudes vs CPU %.1e\n",
           q.at("plan").at("statements").d, q.at("plan").at("dispatches").d, g.at("compute_passes").d, g.at("resident").at("uploads").d, g.at("verify").at("amps").d);
    for (const J& x : g.at("sweep").a) printf("#   sweep %7.0f amplitudes: CPU %.2f ms, GPU %.2f ms\n", x.at("amps").d, x.at("cpu").d, x.at("gpu").d);
  }
  page.expect("#qp-note", {"on webgpu", "identical masks, within tolerance"});
  // The adaptive plan on WebGPU: its register widths and fused (cos^2) rotations give the CPU fallback's words.
  page.js("window.__qpipe = null; document.getElementById('qp-adaptive').checked = true");
  page.click("#qp-run");
  page.wait("window.__qpipe", 300000, "QPU pipeline on WebGPU (adaptive)");
  {
    const J q = page.js("window.__qpipe");
    const J& g = q.at("gpu");
    if (q.at("error").t == 's' || q.at("backend").s != "webgpu" || !q.at("parity").d || !q.at("classical").d || g.t != 'o' || !g.at("cpu_identical").d || g.at("words_differ").d != 0 ||
        !g.at("verify").at("fusion").d || !(g.at("verify").at("amps").d <= 1e-5) || !q.at("adaptive").at("enabled").d)
      fail("QPU pipeline on WebGPU (adaptive): " + jstr(q));
    printf("#   adaptive: %.0f lanes, amplitudes %.0f -> %.0f; WebGPU words identical to the CPU fallback\n", q.at("adaptive").at("lanes").d,
           q.at("adaptive").at("amplitudes").at("fixed").d, q.at("adaptive").at("amplitudes").at("adaptive").d);
  }
  page.js("document.getElementById('qp-adaptive').checked = false");
  // The .syn editor's live parity on WebGPU: the program's questions and checks answered under classical, QPU and the GPU's
  // decision tables agree, line by line.
  page.js("window.__synParity = null");
  page.fill("#syn-src", "rule latency(\"Checkout Service\") <= 300 ms\nask impact(\"Ledger DB\").*.entity\nexpect impact(\"Ledger DB\").*.entity has [\"Checkout Service\"]\n");
  page.wait("window.__synParity", 120000, "live parity on WebGPU");
  {
    const J s = page.js("window.__synParity");
    if (s.at("error").t == 's' || !s.at("agree").d || s.at("ran").a.size() != 3 || s.at("ran").a[2].s != "webgpu" || !s.at("unavailable").a.empty()) fail(".syn live parity on WebGPU: " + jstr(s));
    printf("#   .syn live parity: classical, qpu and webgpu agree on %.0f line(s), %s ms\n", s.at("compared").d, jstr(s.at("ms")).c_str());
  }
  if (!br.errors.empty()) fail("page errors (WebGPU): " + br.errors[0]);
  page.close();
  printf("webgpu parity passed\n");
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
      page_test(br, url ? target : server.url());
      Browser gbr;  // a second browser with WebGPU on
      gbr.webgpu = true;
      gbr.launch();
      gpu_test(gbr, url ? target : server.url());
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
