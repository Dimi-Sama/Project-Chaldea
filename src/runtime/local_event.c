#include "local_event.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fgo_status fgo_event_policy_parse(const char *text, fgo_event_policy *out) {
    if (!out) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    if (!text || !*text || !strcmp(text, "all")) { out->all = 1; return FGO_OK; }
    if (!strcmp(text, "off") || !strcmp(text, "0") || !strcmp(text, "none")) return FGO_OK;
    const char *p = text;
    while (*p) {
        char *end = NULL;
        const long v = strtol(p, &end, 10);
        if (end == p || v < 1 || v > 99999 || out->count >= 32) { memset(out, 0, sizeof *out); return FGO_INVALID; }
        out->singularity[out->count++] = (int32_t)v;
        if (*end == ',') ++end;
        else if (*end) { memset(out, 0, sizeof *out); return FGO_INVALID; }
        p = end;
    }
    return FGO_OK;
}

int32_t fgo_event_singularity_of_set(const char *set) {
    if (!set || strncmp(set, "QST_SING_", 9)) return -1;
    const char *d = set + 9;
    int32_t v = 0;
    for (int i = 0; i < 4; ++i) { if (d[i] < '0' || d[i] > '9') return -1; v = v * 10 + (d[i] - '0'); }
    return d[4] ? -1 : v;
}

/* value of "key=" at the start of a line, as an integer; 0 when absent */
static int line_value(const char *text, size_t bytes, const char *key, const char **value, size_t *length) {
    const size_t k = strlen(key);
    for (size_t i = 0; i + k <= bytes; ++i) {
        if ((i == 0 || text[i - 1] == '\n') && !memcmp(text + i, key, k)) {
            size_t j = i + k;
            while (j < bytes && text[j] != '\r' && text[j] != '\n') ++j;
            *value = text + i + k; *length = j - i - k;
            return 1;
        }
    }
    return 0;
}

int fgo_event_parse_quest_prop(const char *text, size_t bytes, fgo_event_quest *out) {
    const char *v; size_t n; char buf[32];
    if (!text || !out) return 0;
    memset(out, 0, sizeof *out);
    if (!line_value(text, bytes, "quest_id=", &v, &n) || !n || n >= sizeof buf) return 0;
    memcpy(buf, v, n); buf[n] = 0;
    char *end; const unsigned long id = strtoul(buf, &end, 10);
    if (*end || !id || id > 0xffffffu) return 0;
    if (!line_value(text, bytes, "singular_point_id=", &v, &n) || !n || n >= sizeof buf) return 0;
    memcpy(buf, v, n); buf[n] = 0;
    const long sp = strtol(buf, &end, 10);
    if (*end || sp < 0 || sp > 99999) return 0;
    if (!line_value(text, bytes, "quest_type=", &v, &n)) return 0;
    out->quest_id = (uint32_t)id;
    out->singularity_id = (int32_t)sp;
    out->is_event = n == 5 && !memcmp(v, "EVENT", 5);
    return 1;
}

static int policy_wants(const fgo_event_policy *p, int32_t singularity) {
    if (p->all) return 1;
    for (uint32_t i = 0; i < p->count; ++i) if (p->singularity[i] == singularity) return 1;
    return 0;
}

fgo_status fgo_event_archive_build(const fgo_event_descriptor *d, uint32_t nd, const fgo_event_quest *q, uint32_t nq,
                                   const fgo_event_policy *policy, fgo_event_archive *out) {
    if (!out || !policy || (nd && !d) || (nq && !q)) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    for (uint32_t i = 0; i < nd; ++i) {
        const fgo_event_descriptor *e = &d[i];
        if (e->singularity_id < 0 || !e->direct_quest_list || e->image_data_set_id < 0 || !policy_wants(policy, e->singularity_id)) continue;
        uint32_t quests = 0;
        for (uint32_t k = 0; k < nq; ++k) if (q[k].is_event && q[k].singularity_id == e->singularity_id) ++quests;
        if (!quests) continue;
        uint32_t slot = out->count;
        for (uint32_t k = 0; k < out->count; ++k)
            if (out->events[k].singularity_id == e->singularity_id) { slot = k; break; }
        if (slot < out->count) {                                   /* a reissue: keep the higher descriptor id */
            if (e->event_id <= out->events[slot].event_id) continue;
        } else {
            if (out->count >= FGO_EVENT_MAX) return FGO_INVALID;
            ++out->count;
        }
        out->events[slot] = *e;
        out->quest_count[slot] = quests;
    }
    for (uint32_t i = 1; i < out->count; ++i)                      /* newest descriptor first: the Terminal's priority order */
        for (uint32_t j = i; j > 0 && out->events[j].event_id > out->events[j - 1].event_id; --j) {
            fgo_event_descriptor t = out->events[j]; out->events[j] = out->events[j - 1]; out->events[j - 1] = t;
            uint32_t c = out->quest_count[j]; out->quest_count[j] = out->quest_count[j - 1]; out->quest_count[j - 1] = c;
        }
    return FGO_OK;
}

uint32_t fgo_event_open_rows_json(const fgo_event_archive *a, char *out, uint32_t cap) {
    if (!a || !out || cap < 3) return 0;
    uint32_t o = 0;
    out[o++] = '[';
    for (uint32_t i = 0; i < a->count; ++i) {
        const fgo_event_descriptor *e = &a->events[i];
        const int n = snprintf(out + o, cap - o,
            "%s{\"tlf_open_id\":%d,\"start_time\":\"" FGO_EVENT_OPEN_TIME "\",\"acceptance_end_time\":\"" FGO_EVENT_CLOSE_TIME "\","
            "\"end_time\":\"" FGO_EVENT_CLOSE_TIME "\",\"tlf_scenario_id\":-1,\"singularity_id\":%d,\"shop_id\":%d,"
            "\"raid_battle_define_id_list\":[],\"tlf_point_item_info_list\":[],\"reward_tab_info_list\":[],\"shop_exist\":0,"
            "\"coop_quest_group\":0,\"image_data_set_id\":%d,\"tlf_guidance_id_list\":[],\"quest_boss_subdue_singularity_id\":-1,"
            "\"terminal_disp_priority\":%u,\"gw_open_rule\":0,\"player_skill_setting_id\":0,\"rental_party_setting_id\":-1,"
            "\"grail_war_id\":-1,\"battle_score_id\":-1,\"score_ranking_info_list\":[],\"gw_start_time\":\"" FGO_EVENT_OPEN_TIME "\","
            "\"gw_end_time\":\"" FGO_EVENT_CLOSE_TIME "\"}",
            i ? "," : "", e->event_id, e->singularity_id, e->shop_id, e->image_data_set_id, a->count - i);
        if (n < 0 || (uint32_t)n >= cap - o) return 0;
        o += (uint32_t)n;
    }
    if (o + 2 > cap) return 0;
    out[o++] = ']'; out[o] = 0;
    return o;
}

uint32_t fgo_event_force_rows_json(const fgo_event_archive *a, const fgo_event_quest *q, uint32_t nq, char *out, uint32_t cap) {
    if (!a || !out || cap < 3 || (nq && !q)) return 0;
    uint32_t o = 0, rows = 0;
    out[o++] = '[';
    for (uint32_t k = 0; k < nq; ++k) {
        int held = 0;
        for (uint32_t i = 0; i < a->count && !held; ++i) held = q[k].is_event && q[k].singularity_id == a->events[i].singularity_id;
        if (!held) continue;
        const int n = snprintf(out + o, cap - o, "%s{\"quest_id\":%u,\"quest_open\":\"" FGO_EVENT_OPEN_TIME "\",\"quest_close\":\"" FGO_EVENT_CLOSE_TIME "\"}",
                               rows ? "," : "", q[k].quest_id);
        if (n < 0 || (uint32_t)n >= cap - o) return 0;
        o += (uint32_t)n; ++rows;
    }
    if (o + 2 > cap) return 0;
    out[o++] = ']'; out[o] = 0;
    return o;
}
