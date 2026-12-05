#pragma once
#include <string>
#include <vector>

struct CastTarget {
    std::string name;
    std::string type; /* "tv", "audio", "group" */
};

struct CastStatus {
    bool valid = false;
    std::string state;   /* "idle", "PLAYING", "BUFFERING", "UNKNOWN", "offline" */
    std::string title;
    std::string source;
    double volume = 0.4;
    bool has_volume = false;
    bool muted = false;
    bool capture = false;
};

struct ApiEvent {
    enum Kind {
        STATUS_OK,
        TARGETS_OK,
        ACTION_OK,
        ACTION_ERR
    } kind = STATUS_OK;
    CastStatus status;
    std::vector<CastTarget> targets;
    std::string current_target;
    std::string message;
    bool playing_hint = false;
    bool has_playing_hint = false;
};

void api_init();
void api_shutdown();

void api_fetch_status();
void api_fetch_targets(bool refresh);
void api_cast_to(const std::string &name, bool stop_first);
void api_toggle_play(bool currently_playing);
void api_set_volume(double val);
void api_set_mute(bool muted);

/* Drain any completed results (main thread). Returns true if any events were popped. */
bool api_poll_events(std::vector<ApiEvent> &out);
