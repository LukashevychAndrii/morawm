#include "bar/bar.h"

#include "common/dpi.h"

mora_bar_metrics_t mora_bar_metrics(UINT dpi)
{
    mora_bar_metrics_t metrics = {
        .height = mora_scale(28, dpi),
        .inset = mora_scale(14, dpi),
        .mark = mora_scale(28, dpi),
        .spacing = mora_scale(14, dpi),
        .cell = mora_scale(24, dpi),
        .slot_icon = mora_scale(16, dpi),
        .hairline = max(1, mora_scale(1, dpi)),
        .radius = mora_scale(6, dpi),
        .key = mora_scale(16, dpi),
        .font_height = mora_scale(11, dpi),
        .title_height = mora_scale(12, dpi),
        .media = mora_scale(280, dpi),
        .button = mora_scale(22, dpi),
        .button_glyph = mora_scale(10, dpi),
        .icon = mora_scale(18, dpi),
        .icon_gap = mora_scale(5, dpi),
        .tracking = max(1, mora_scale(1, dpi)),
        .chip_padding = mora_scale(7, dpi),
        .chip_gap = mora_scale(2, dpi),
        .chip_text = mora_scale(150, dpi),
        .chip_text_min = mora_scale(36, dpi),
    };

    metrics.origin = metrics.inset + metrics.mark + 2 * metrics.spacing;

    return metrics;
}

mora_bar_slot_t mora_bar_slot(const mora_workspace_state_t* state, mora_index_t monitor, mora_index_t workspace)
{
    if (monitor >= state->monitor_count || workspace >= MORA_WORKSPACE_COUNT) {
        return MORA_SLOT_EMPTY;
    }
    if (state->active_workspace[monitor] == workspace) {
        return MORA_SLOT_SHOWN;
    }
    if (mora_workspace_is_active(state, workspace)) {
        return MORA_SLOT_ELSEWHERE;
    }

    const workspace_t* entry = &state->workspaces[workspace];

    if (entry->window_count == 0) {
        return MORA_SLOT_EMPTY;
    }
    return entry->monitor_index == monitor ? MORA_SLOT_OCCUPIED : MORA_SLOT_ELSEWHERE;
}

int mora_bar_slot_width(const mora_bar_metrics_t* metrics, UINT icons)
{
    return metrics->cell + (int)icons * (metrics->slot_icon + metrics->icon_gap) + (icons ? metrics->icon_gap : 0);
}

int mora_bar_workspaces_right(const mora_bar_metrics_t* metrics, const UINT icons[MORA_WORKSPACE_COUNT])
{
    int right = metrics->origin;

    for (mora_index_t i = 0; i < MORA_WORKSPACE_COUNT; ++i) {
        right += mora_bar_slot_width(metrics, icons[i]);
    }
    return right;
}

mora_index_t mora_bar_hit_workspace(const mora_bar_metrics_t* metrics, const UINT icons[MORA_WORKSPACE_COUNT],
    int x, int y)
{
    if (x < metrics->origin || y < 0 || y >= metrics->height) {
        return MORA_INVALID_INDEX;
    }

    int left = metrics->origin;

    for (mora_index_t i = 0; i < MORA_WORKSPACE_COUNT; ++i) {
        left += mora_bar_slot_width(metrics, icons[i]);

        if (x < left) {
            return i;
        }
    }
    return MORA_INVALID_INDEX;
}
