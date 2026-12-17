#include "../src/platform/config_parse.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

int g_pass = 0;

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        std::exit(1);
    }
    ++g_pass;
}

void TestToggleAndBatchTokens() {
    bool v = false;
    Check(dst::config::ParseToggleString("on", v) && v, "ParseToggleString('on')");
    Check(dst::config::ParseToggleString("  TRUE \n", v) && v, "ParseToggleString('TRUE')");
    Check(dst::config::ParseToggleString("1", v) && v, "ParseToggleString('1')");
    Check(dst::config::ParseToggleString("Yes", v) && v, "ParseToggleString('Yes')");

    Check(dst::config::ParseToggleString("off", v) && !v, "ParseToggleString('off')");
    Check(dst::config::ParseToggleString("  FALSE\r\n", v) && !v, "ParseToggleString('FALSE')");
    Check(dst::config::ParseToggleString("0", v) && !v, "ParseToggleString('0')");
    Check(dst::config::ParseToggleString("no", v) && !v, "ParseToggleString('no')");

    Check(!dst::config::ParseToggleString("", v), "ParseToggleString empty");
    Check(!dst::config::ParseToggleString("maybe", v), "ParseToggleString invalid");

    std::string mode;
    Check(dst::config::ParseBatchModeToken("off", mode) && mode == "off", "ParseBatchModeToken off");
    Check(dst::config::ParseBatchModeToken("0", mode) && mode == "off", "ParseBatchModeToken 0 alias");
    Check(dst::config::ParseBatchModeToken("false", mode) && mode == "off", "ParseBatchModeToken false alias");
    Check(dst::config::ParseBatchModeToken("  ALL \n", mode) && mode == "all", "ParseBatchModeToken ALL");
    Check(dst::config::ParseBatchModeToken("v3", mode) && mode == "all", "ParseBatchModeToken v3 alias");
    Check(dst::config::ParseBatchModeToken("on", mode) && mode == "all", "ParseBatchModeToken on alias");
    Check(dst::config::ParseBatchModeToken("1", mode) && mode == "all", "ParseBatchModeToken 1 alias");
    Check(dst::config::ParseBatchModeToken("true", mode) && mode == "all", "ParseBatchModeToken true alias");
    Check(dst::config::ParseBatchModeToken("dxt5_atlas", mode) && mode == "dxt5_atlas", "ParseBatchModeToken dxt5_atlas");
    Check(dst::config::ParseBatchModeToken("DXT5", mode) && mode == "dxt5_atlas", "ParseBatchModeToken DXT5 alias");
    Check(dst::config::ParseBatchModeToken("rt_atlas # dynamic rt", mode) && mode == "rt_atlas", "ParseBatchModeToken rt_atlas");
    Check(dst::config::ParseBatchModeToken("rt", mode) && mode == "rt_atlas", "ParseBatchModeToken rt alias");
    Check(dst::config::ParseBatchModeToken("pigman\r\n", mode) && mode == "pigman", "ParseBatchModeToken pigman");
    Check(dst::config::ParseBatchModeToken("telemetry # note", mode) && mode == "telemetry", "ParseBatchModeToken telemetry with trailing note");
    Check(!dst::config::ParseBatchModeToken("invalid", mode), "ParseBatchModeToken invalid");
    Check(!dst::config::ParseBatchModeToken("   ", mode), "ParseBatchModeToken blank");

    int fps = -999;
    Check(dst::config::ParseFpsLimitToken("-1", fps) && fps == dst::config::kFpsLimitVsync, "ParseFpsLimitToken -1 (vsync)");
    Check(dst::config::ParseFpsLimitToken("  VSync \n", fps) && fps == dst::config::kFpsLimitVsync, "ParseFpsLimitToken vsync");
    Check(dst::config::ParseFpsLimitToken("v-sync # match display", fps) && fps == dst::config::kFpsLimitVsync, "ParseFpsLimitToken v-sync");
    Check(dst::config::ParseFpsLimitToken("sync", fps) && fps == dst::config::kFpsLimitVsync, "ParseFpsLimitToken sync");
    Check(dst::config::ParseFpsLimitToken("0", fps) && fps == 0, "ParseFpsLimitToken 0");
    Check(dst::config::ParseFpsLimitToken("  UNLIMITED \n", fps) && fps == 0, "ParseFpsLimitToken unlimited");
    Check(dst::config::ParseFpsLimitToken("off", fps) && fps == 0, "ParseFpsLimitToken off");
    Check(dst::config::ParseFpsLimitToken("60", fps) && fps == 60, "ParseFpsLimitToken 60");
    Check(dst::config::ParseFpsLimitToken("120 # 120hz", fps) && fps == 120, "ParseFpsLimitToken 120 with note");
    Check(dst::config::ParseFpsLimitToken("144", fps) && fps == 144, "ParseFpsLimitToken 144");
    Check(dst::config::ParseFpsLimitToken("240", fps) && fps == 240, "ParseFpsLimitToken 240");
    Check(dst::config::ParseFpsLimitToken("1000", fps) && fps == 1000, "ParseFpsLimitToken 1000");
    Check(!dst::config::ParseFpsLimitToken("", fps), "ParseFpsLimitToken empty");
    Check(!dst::config::ParseFpsLimitToken("-2", fps), "ParseFpsLimitToken negative");
    Check(!dst::config::ParseFpsLimitToken("15", fps), "ParseFpsLimitToken below 30");
    Check(!dst::config::ParseFpsLimitToken("1001", fps), "ParseFpsLimitToken above 1000");
    Check(!dst::config::ParseFpsLimitToken("fast", fps), "ParseFpsLimitToken invalid");

    std::printf("[PASS] test_toggle_and_batch_tokens\n");
}

void TestKleiPersistentJson() {
    dst::config::NativeSettingsData data;
    const std::string klei_raw =
        "KLEI     1 {\"batch_mode\":\"off\",\"anim_interp\":false,\"updated_at\":1765913200}";
    Check(dst::config::ParseNativeSettingsJson(klei_raw, data), "Parse KLEI header json");
    Check(data.has_batch_mode && data.batch_mode == "off", "KLEI batch_mode == off");
    Check(data.has_anim_interp && !data.anim_interp, "KLEI anim_interp == false");

    const std::string plain_raw =
        "  { \"unknown_obj\": {\"a\":1}, \"anim_interp\" : \"on\" , \"batch_mode\" : \"ALL\" } \n";
    Check(dst::config::ParseNativeSettingsJson(plain_raw, data), "Parse plain json with unknown nested obj");
    Check(data.has_batch_mode && data.batch_mode == "all", "Plain batch_mode == all");
    Check(data.has_anim_interp && data.anim_interp, "Plain anim_interp == true");

    const std::string num_raw = "{\"anim_interp\": 0, \"updated_at\": 123, \"batch_mode\": \"pigman\"}";
    Check(dst::config::ParseNativeSettingsJson(num_raw, data), "Parse numeric toggle json");
    Check(data.has_batch_mode && data.batch_mode == "pigman", "Numeric batch_mode == pigman");
    Check(data.has_anim_interp && !data.anim_interp, "Numeric anim_interp == false");

    const std::string one_raw = "{\"anim_interp\": 1, \"extra_arr\": [1, \"x\"]}";
    Check(dst::config::ParseNativeSettingsJson(one_raw, data), "Parse partial numeric toggle json");
    Check(!data.has_batch_mode, "Partial json has_batch_mode == false");
    Check(data.has_anim_interp && data.anim_interp, "Partial json anim_interp == true");
    Check(!data.has_fps_limit, "Partial json has_fps_limit == false");

    const std::string fps_raw =
        "KLEI     1 {\"batch_mode\":\"all\",\"anim_interp\":true,\"fps_limit\":144,\"updated_at\":1765913201}";
    Check(dst::config::ParseNativeSettingsJson(fps_raw, data), "Parse KLEI json with fps_limit");
    Check(data.has_fps_limit && data.fps_limit == 144, "KLEI fps_limit == 144");

    const std::string fps_only_raw = "{\"fps_limit\":\"unlimited\"}";
    Check(dst::config::ParseNativeSettingsJson(fps_only_raw, data), "Parse fps_limit-only json");
    Check(data.has_fps_limit && data.fps_limit == 0, "fps_limit unlimited == 0");

    const std::string fps_vsync_num_raw = "{\"fps_limit\":-1}";
    Check(dst::config::ParseNativeSettingsJson(fps_vsync_num_raw, data), "Parse numeric vsync fps_limit json");
    Check(data.has_fps_limit && data.fps_limit == dst::config::kFpsLimitVsync, "fps_limit -1 == vsync");

    const std::string fps_vsync_str_raw = "{\"fps_limit\":\"vsync\"}";
    Check(dst::config::ParseNativeSettingsJson(fps_vsync_str_raw, data), "Parse string vsync fps_limit json");
    Check(data.has_fps_limit && data.fps_limit == dst::config::kFpsLimitVsync, "fps_limit 'vsync' == vsync");

    const std::string dxt5_raw = "{\"batch_mode\":\"dxt5_atlas\",\"anim_interp\":true}";
    Check(dst::config::ParseNativeSettingsJson(dxt5_raw, data), "Parse dxt5_atlas batch_mode json");
    Check(data.has_batch_mode && data.batch_mode == "dxt5_atlas", "batch_mode == dxt5_atlas");

    const std::string rt_raw = "{\"batch_mode\":\"rt_atlas\",\"anim_interp\":false}";
    Check(dst::config::ParseNativeSettingsJson(rt_raw, data), "Parse rt_atlas batch_mode json");
    Check(data.has_batch_mode && data.batch_mode == "rt_atlas", "batch_mode == rt_atlas");

    Check(!dst::config::ParseNativeSettingsJson("", data), "Reject empty json");
    Check(!dst::config::ParseNativeSettingsJson("not json at all", data), "Reject non-json");
    Check(!dst::config::ParseNativeSettingsJson("{\"unknown\":true}", data), "Reject json without known keys");
    Check(!dst::config::ParseNativeSettingsJson("{\"batch_mode\":", data), "Reject truncated json");

    std::printf("[PASS] test_klei_persistent_json\n");
}

void TestPickNewerSetting() {
    std::string out_mode;
    Check(dst::config::PickNewerSetting<std::string>(true, 200, "off", true, 100, "all", out_mode) && out_mode == "off",
          "Mod newer wins");
    Check(dst::config::PickNewerSetting<std::string>(true, 100, "off", true, 200, "all", out_mode) && out_mode == "all",
          "Txt newer wins");
    Check(dst::config::PickNewerSetting<std::string>(true, 150, "pigman", true, 150, "all", out_mode) && out_mode == "pigman",
          "Equal mtime prefers mod");
    Check(dst::config::PickNewerSetting<std::string>(true, 10, "telemetry", false, 0, "all", out_mode) && out_mode == "telemetry",
          "Mod only wins");
    Check(dst::config::PickNewerSetting<std::string>(false, 0, "off", true, 10, "all", out_mode) && out_mode == "all",
          "Txt only wins");
    Check(!dst::config::PickNewerSetting<std::string>(false, 0, "off", false, 0, "all", out_mode),
          "Neither returns false");

    bool out_bool = false;
    Check(dst::config::PickNewerSetting<bool>(true, 50, true, true, 40, false, out_bool) && out_bool,
          "Bool mod newer wins");

    std::printf("[PASS] test_pick_newer_setting\n");
}

} // namespace

int main() {
    TestToggleAndBatchTokens();
    TestKleiPersistentJson();
    TestPickNewerSetting();
    std::printf("All host config tests passed (%d checks).\n", g_pass);
    return 0;
}
