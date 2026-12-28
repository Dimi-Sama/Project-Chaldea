/* Offline event archive (src/runtime/local_event.h): policy, quest_prop reading, the held-event choice and the JSON rows the
   image's own readers take. Owned fixtures only. */
#include "local_event.h"
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(test) do { checks++;if(!(test)){fprintf(stderr,"local event contract line %d: %s\n",__LINE__,#test);return 1;} } while(0)

int main(void) {
    fgo_event_policy p;
    CHECK(fgo_event_policy_parse(NULL, &p) == FGO_OK && p.all);
    CHECK(fgo_event_policy_parse("", &p) == FGO_OK && p.all);
    CHECK(fgo_event_policy_parse("all", &p) == FGO_OK && p.all);
    CHECK(fgo_event_policy_parse("off", &p) == FGO_OK && !p.all && !p.count);
    CHECK(fgo_event_policy_parse("8021,8031", &p) == FGO_OK && !p.all && p.count == 2 && p.singularity[1] == 8031);
    CHECK(fgo_event_policy_parse("8021,x", &p) == FGO_INVALID && !p.count && !p.all);
    CHECK(fgo_event_policy_parse("8021;8031", &p) == FGO_INVALID);
    CHECK(fgo_event_policy_parse(NULL, NULL) == FGO_INVALID);

    CHECK(fgo_event_singularity_of_set("QST_SING_8021") == 8021);
    CHECK(fgo_event_singularity_of_set("QST_SING_802") == -1 && fgo_event_singularity_of_set("QST_SING_80211") == -1);
    CHECK(fgo_event_singularity_of_set("SEL_COOP_QST_0002") == -1 && fgo_event_singularity_of_set(NULL) == -1);

    static const char prop[] = "\xef\xbb\xbf utf8-dos\r\n\r\nquest_id=000466\r\nquest_name=x\r\nsingular_point_id=8021\r\nquest_type=EVENT\r\n";
    static const char main_prop[] = "quest_id=000001\nsingular_point_id=0\nquest_type=MAIN\n";
    static const char broken[] = "quest_id=abc\nsingular_point_id=1\nquest_type=EVENT\n";
    fgo_event_quest q;
    CHECK(fgo_event_parse_quest_prop(prop, sizeof prop - 1, &q) == 1 && q.quest_id == 466 && q.singularity_id == 8021 && q.is_event);
    CHECK(fgo_event_parse_quest_prop(main_prop, sizeof main_prop - 1, &q) == 1 && q.quest_id == 1 && !q.singularity_id && !q.is_event);
    CHECK(fgo_event_parse_quest_prop(broken, sizeof broken - 1, &q) == 0);
    CHECK(fgo_event_parse_quest_prop("quest_type=EVENT\n", 17, &q) == 0);

    /* descriptors: 8021 (direct), 8022 twice (a reissue: the higher id wins), 8035 (not direct), a co-op set, 8099 without quests */
    const fgo_event_descriptor d[] = {
        {22, 24, 20, 8021, 1}, {21, 23, 21, 8022, 1}, {28, 30, 21, 8022, 1}, {40, 42, 38, 8035, 0}, {2, 2, 2, -1, 1}, {60, 61, 50, 8099, 1}};
    const fgo_event_quest qs[] = {{1, 0, 0}, {466, 8021, 1}, {467, 8021, 1}, {500, 8022, 1}, {681, 8035, 1}, {9000, 9000, 0}};
    fgo_event_archive a;
    CHECK(fgo_event_policy_parse("all", &p) == FGO_OK);
    CHECK(fgo_event_archive_build(d, 6, qs, 6, &p, &a) == FGO_OK);
    CHECK(a.count == 2);
    CHECK(a.events[0].singularity_id == 8022 && a.events[0].event_id == 28 && a.quest_count[0] == 1);   /* newest first, reissue kept */
    CHECK(a.events[1].singularity_id == 8021 && a.events[1].image_data_set_id == 24 && a.quest_count[1] == 2);
    CHECK(fgo_event_policy_parse("8021", &p) == FGO_OK && fgo_event_archive_build(d, 6, qs, 6, &p, &a) == FGO_OK && a.count == 1);
    CHECK(fgo_event_policy_parse("off", &p) == FGO_OK && fgo_event_archive_build(d, 6, qs, 6, &p, &a) == FGO_OK && a.count == 0);
    CHECK(fgo_event_archive_build(NULL, 3, qs, 6, &p, &a) == FGO_INVALID);

    char json[4096];
    CHECK(fgo_event_policy_parse("all", &p) == FGO_OK && fgo_event_archive_build(d, 6, qs, 6, &p, &a) == FGO_OK);
    uint32_t n = fgo_event_open_rows_json(&a, json, sizeof json);
    CHECK(n > 0 && n == strlen(json) && json[0] == '[' && json[n - 1] == ']');
    CHECK(strstr(json, "\"tlf_open_id\":28,") && strstr(json, "\"singularity_id\":8021,\"shop_id\":20,") && strstr(json, "\"image_data_set_id\":24,"));
    CHECK(strstr(json, "\"tlf_scenario_id\":-1,") && strstr(json, "\"rental_party_setting_id\":-1,") && strstr(json, "\"terminal_disp_priority\":2,"));
    CHECK(!strstr(json, "8035") && !strstr(json, "8099"));
    CHECK(fgo_event_open_rows_json(&a, json, 100) == 0);
    n = fgo_event_force_rows_json(&a, qs, 6, json, sizeof json);
    CHECK(n > 0 && strstr(json, "{\"quest_id\":466,\"quest_open\":\"" FGO_EVENT_OPEN_TIME "\",\"quest_close\":\"" FGO_EVENT_CLOSE_TIME "\"}"));
    CHECK(strstr(json, "\"quest_id\":467,") && strstr(json, "\"quest_id\":500,") && !strstr(json, "\"quest_id\":681,") && !strstr(json, "\"quest_id\":1,"));
    CHECK(!strstr(json, "\"quest_id\":9000,"));
    fgo_event_archive empty; memset(&empty, 0, sizeof empty);
    CHECK(fgo_event_open_rows_json(&empty, json, sizeof json) == 2 && !strcmp(json, "[]"));
    CHECK(fgo_event_force_rows_json(&empty, qs, 6, json, sizeof json) == 2 && !strcmp(json, "[]"));
    printf("PASS local event: %u checks; policy, quest_prop, held events (direct lists, reissues, policy), open and force rows\n", checks);
    return 0;
}
