#include "http_api.h"
#include <json-c/json.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <stdio.h>
#include <string.h>

struct ApiJob {
    enum Type { STATUS, TARGETS, CAST_TO, TOGGLE, VOLUME, MUTE } type;
    bool flag = false;
    double value = 0.0;
    std::string text;
};

static std::mutex g_job_mtx;
static std::condition_variable g_job_cv;
static std::deque<ApiJob> g_jobs;
static bool g_quit = false;

static std::mutex g_evt_mtx;
static std::deque<ApiEvent> g_events;

static std::thread g_worker;

static std::string http_request(const std::string &path, bool post, long timeout_s = 10) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return "";

    struct timeval tv;
    tv.tv_sec = timeout_s;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8081);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return "";
    }

    std::string req = std::string(post ? "POST " : "GET ") + "/api/" + path +
                      " HTTP/1.1\r\nHost: 127.0.0.1:8081\r\nConnection: close\r\n";
    if (post) req += "Content-Length: 0\r\n";
    req += "\r\n";

    size_t sent = 0;
    while (sent < req.size()) {
        ssize_t n = send(fd, req.data() + sent, req.size() - sent, 0);
        if (n <= 0) { close(fd); return ""; }
        sent += (size_t)n;
    }

    std::string raw;
    char buf[4096];
    while (true) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, (size_t)n);
    }
    close(fd);

    size_t hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) return "";
    return raw.substr(hdr_end + 4);
}

static std::string url_encode(const std::string &s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

static const char *jstr(json_object *obj, const char *key) {
    json_object *v = NULL;
    if (!obj || !json_object_object_get_ex(obj, key, &v) || !v) return NULL;
    if (json_object_is_type(v, json_type_null)) return NULL;
    return json_object_get_string(v);
}

static bool jbool(json_object *obj, const char *key, bool def = false) {
    json_object *v = NULL;
    if (!obj || !json_object_object_get_ex(obj, key, &v) || !v) return def;
    if (json_object_is_type(v, json_type_null)) return def;
    return json_object_get_boolean(v) != 0;
}

static CastStatus parse_status(const std::string &raw) {
    CastStatus st;
    if (raw.empty()) {
        st.state = "offline";
        return st;
    }
    json_object *root = json_tokener_parse(raw.c_str());
    if (!root) {
        st.state = "offline";
        return st;
    }
    const char *s = jstr(root, "state");
    if (s) {
        st.valid = true;
        st.state = s;
    } else {
        st.state = "offline";
    }
    if (const char *t = jstr(root, "title")) st.title = t;
    if (const char *src = jstr(root, "source")) st.source = src;
    st.muted = jbool(root, "muted", false);
    st.capture = jbool(root, "capture", false);
    json_object *vol = NULL;
    if (json_object_object_get_ex(root, "volume", &vol) && vol &&
        !json_object_is_type(vol, json_type_null)) {
        st.volume = json_object_get_double(vol);
        st.has_volume = true;
    }
    json_object_put(root);
    return st;
}

static void push_event(const ApiEvent &ev) {
    std::lock_guard<std::mutex> lk(g_evt_mtx);
    g_events.push_back(ev);
}

static void run_job(const ApiJob &job) {
    if (job.type == ApiJob::STATUS) {
        ApiEvent ev;
        ev.kind = ApiEvent::STATUS_OK;
        ev.status = parse_status(http_request("status", false, 5));
        push_event(ev);
        return;
    }

    if (job.type == ApiJob::TARGETS) {
        std::string raw = http_request(job.flag ? "targets?refresh=1" : "targets", false, 20);
        ApiEvent ev;
        ev.kind = ApiEvent::TARGETS_OK;
        json_object *root = raw.empty() ? NULL : json_tokener_parse(raw.c_str());
        if (root) {
            if (const char *cur = jstr(root, "current")) ev.current_target = cur;
            json_object *arr = NULL;
            if (json_object_object_get_ex(root, "targets", &arr) &&
                json_object_is_type(arr, json_type_array)) {
                size_t n = json_object_array_length(arr);
                for (size_t i = 0; i < n; i++) {
                    json_object *item = json_object_array_get_idx(arr, i);
                    const char *name = jstr(item, "name");
                    const char *type = jstr(item, "type");
                    if (name && name[0]) {
                        CastTarget t;
                        t.name = name;
                        t.type = type ? type : "tv";
                        ev.targets.push_back(t);
                    }
                }
            }
            json_object_put(root);
        }
        if (ev.targets.empty() && raw.empty()) {
            ev.message = "Helper offline on :8081";
        }
        push_event(ev);
        return;
    }

    if (job.type == ApiJob::CAST_TO) {
        if (job.flag) {
            http_request("stop", true, 10);
        }
        std::string sel = http_request("select?target=" + url_encode(job.text), true, 10);
        json_object *rs = sel.empty() ? NULL : json_tokener_parse(sel.c_str());
        bool sel_ok = rs && jbool(rs, "ok", false);
        const char *sel_err = rs ? jstr(rs, "error") : NULL;
        std::string err_msg = sel_err ? sel_err : "";
        if (rs) json_object_put(rs);
        if (!sel_ok) {
            ApiEvent ev;
            ev.kind = ApiEvent::ACTION_ERR;
            ev.message = err_msg.empty() ? "Select failed" : ("Select failed: " + err_msg);
            push_event(ev);
            return;
        }
        std::string st = http_request("start", true, 28);
        json_object *rst = st.empty() ? NULL : json_tokener_parse(st.c_str());
        bool ok = rst && jbool(rst, "ok", false);
        const char *err = rst ? jstr(rst, "error") : NULL;
        std::string e = err ? err : "";
        if (rst) json_object_put(rst);

        ApiEvent ev;
        ev.kind = ok ? ApiEvent::ACTION_OK : ApiEvent::ACTION_ERR;
        ev.current_target = job.text;
        ev.has_playing_hint = true;
        ev.playing_hint = ok;
        ev.message = ok ? ("Playing on " + job.text) : (e.empty() ? "Start failed" : ("Failed: " + e));
        push_event(ev);

        ApiEvent st_ev;
        st_ev.kind = ApiEvent::STATUS_OK;
        st_ev.status = parse_status(http_request("status", false, 5));
        push_event(st_ev);
        return;
    }

    if (job.type == ApiJob::TOGGLE) {
        bool stopping = job.flag;
        std::string res = http_request(stopping ? "stop" : "start", true, stopping ? 10 : 28);
        json_object *r = res.empty() ? NULL : json_tokener_parse(res.c_str());
        bool ok = r && jbool(r, "ok", false);
        const char *err = r ? jstr(r, "error") : NULL;
        std::string e = err ? err : "";
        if (r) json_object_put(r);

        ApiEvent ev;
        ev.kind = ok ? ApiEvent::ACTION_OK : ApiEvent::ACTION_ERR;
        ev.has_playing_hint = ok;
        ev.playing_hint = !stopping;
        if (ok) ev.message = stopping ? "Stopped" : "Playing";
        else ev.message = e.empty() ? (stopping ? "Stop failed" : "Start failed") : e;
        push_event(ev);

        ApiEvent st_ev;
        st_ev.kind = ApiEvent::STATUS_OK;
        st_ev.status = parse_status(http_request("status", false, 5));
        push_event(st_ev);
        return;
    }

    if (job.type == ApiJob::VOLUME) {
        char buf[64];
        snprintf(buf, sizeof(buf), "volume?value=%.2f", job.value);
        std::string res = http_request(buf, true, 8);
        json_object *r = res.empty() ? NULL : json_tokener_parse(res.c_str());
        bool ok = r && jbool(r, "ok", false);
        if (r) json_object_put(r);
        if (!ok) {
            ApiEvent ev;
            ev.kind = ApiEvent::ACTION_ERR;
            ev.message = "Volume failed";
            push_event(ev);
        }
        return;
    }

    if (job.type == ApiJob::MUTE) {
        std::string res = http_request(job.flag ? "mute?state=on" : "mute?state=off", true, 8);
        json_object *r = res.empty() ? NULL : json_tokener_parse(res.c_str());
        bool ok = r && jbool(r, "ok", false);
        if (r) json_object_put(r);

        ApiEvent ev;
        ev.kind = ok ? ApiEvent::ACTION_OK : ApiEvent::ACTION_ERR;
        ev.message = ok ? (job.flag ? "Muted" : "Unmuted") : "Mute failed";
        push_event(ev);

        ApiEvent st_ev;
        st_ev.kind = ApiEvent::STATUS_OK;
        st_ev.status = parse_status(http_request("status", false, 5));
        push_event(st_ev);
        return;
    }
}

static void worker_loop() {
    while (true) {
        ApiJob job;
        {
            std::unique_lock<std::mutex> lk(g_job_mtx);
            g_job_cv.wait(lk, [] { return g_quit || !g_jobs.empty(); });
            if (g_quit && g_jobs.empty()) break;
            job = g_jobs.front();
            g_jobs.pop_front();
        }
        run_job(job);
    }
}

static void enqueue(const ApiJob &job) {
    {
        std::lock_guard<std::mutex> lk(g_job_mtx);
        g_jobs.push_back(job);
    }
    g_job_cv.notify_one();
}

void api_init() {
    g_quit = false;
    g_worker = std::thread(worker_loop);
}

void api_shutdown() {
    {
        std::lock_guard<std::mutex> lk(g_job_mtx);
        g_quit = true;
    }
    g_job_cv.notify_all();
    if (g_worker.joinable()) g_worker.join();
}

void api_fetch_status() {
    ApiJob j; j.type = ApiJob::STATUS;
    enqueue(j);
}

void api_fetch_targets(bool refresh) {
    ApiJob j; j.type = ApiJob::TARGETS; j.flag = refresh;
    enqueue(j);
}

void api_cast_to(const std::string &name, bool stop_first) {
    ApiJob j; j.type = ApiJob::CAST_TO; j.text = name; j.flag = stop_first;
    enqueue(j);
}

void api_toggle_play(bool currently_playing) {
    ApiJob j; j.type = ApiJob::TOGGLE; j.flag = currently_playing;
    enqueue(j);
}

void api_set_volume(double val) {
    ApiJob j; j.type = ApiJob::VOLUME; j.value = val;
    enqueue(j);
}

void api_set_mute(bool muted) {
    ApiJob j; j.type = ApiJob::MUTE; j.flag = muted;
    enqueue(j);
}

bool api_poll_events(std::vector<ApiEvent> &out) {
    std::lock_guard<std::mutex> lk(g_evt_mtx);
    if (g_events.empty()) return false;
    while (!g_events.empty()) {
        out.push_back(g_events.front());
        g_events.pop_front();
    }
    return true;
}
