#pragma once
#include "http_api.h"
#include <stdint.h>
#include <string>
#include <vector>

enum FocusAction {
    ACT_SCAN = 0,
    ACT_TARGET,
    ACT_TOGGLE,
    ACT_VOL_DOWN,
    ACT_VOL_UP,
    ACT_MUTE
};

struct FocusItem {
    double x, y, w, h;
    FocusAction action;
    int target_idx; /* valid when action == ACT_TARGET */
};

struct UiState {
    CastStatus status;
    std::vector<CastTarget> targets;
    std::string current_target;
    std::string toast;
    long long toast_until = 0;
    bool playing = false;
    bool scanning = true;
    int scroll_offset = 0;
    int focus_index = 0;
    std::vector<FocusItem> items;
};

void ui_init();
void ui_shutdown();
void ui_render(uint32_t *pixels, int width, int height, UiState &st);
int ui_hit_test(const UiState &st, double px, double py);
