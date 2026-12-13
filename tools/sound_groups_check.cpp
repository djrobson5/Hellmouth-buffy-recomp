// The rules that sort the game's sounds into the player's sound sliders (src/game/sound_group_rules.h), run on this machine with no window, game
// or settings file: one name of each kind of rule, the edges of the rules (dialogue 849 and 850, a word at the start of a file name or inside it, the
// case and the slash), and, when a list of the disc's sound names is given (a TSV with the name in its first column and the survey's group in its
// second, ~/Projects/Buffy-steps/issue15-audio-survey/sound-names.tsv), every name of it against the group the survey gave it.
// Prints PASS or FAIL for each check; exits 1 on a FAIL. tools/check_sound_groups.sh builds and runs it.
#include <cstdio>
#include <fstream>
#include <map>
#include <string>

#include "game/sound_group_rules.h"

using namespace soundgroups;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

const char* Name(Group g) {
    static const char* const n[] = {"none", "enemies", "grunts", "footsteps", "water", "animals", "ambience"};
    return n[g];
}

void Is(const char* sound, Group want) {
    const Group got = Classify(sound);
    Check(got == want, std::string(sound) + ": " + Name(want) + (got == want ? "" : std::string(", got ") + Name(got)));
}

// the survey's group names, as the sliders take them
Group Slider(const std::string& survey_group) {
    static const std::map<std::string, Group> m = {
        {"enemy_vocal", kEnemies},   {"npc_grunt_dialogue", kEnemies}, {"buffy_grunt_dialogue", kGrunts}, {"footsteps", kFootsteps}, {"cloth", kFootsteps},
        {"env_water", kWater},       {"env_animals", kAnimals},        {"env_ambient", kAmbience},       {"env_weather", kAmbience},  {"env_fire", kAmbience},
        {"env_objects", kAmbience},  {"env_fx", kAmbience},            {"env_crowds", kAmbience}};
    auto it = m.find(survey_group);
    return it == m.end() ? kNone : it->second;
}

}  // namespace

int main(int argc, char** argv) {
    // enemies: the folders of their sounds, and other people's efforts in the general dialogue file from 850
    Is("sound\\chars\\vampires\\vamp_growl_1.wav", kEnemies);
    Is("sound\\chars\\zombies\\zmb_groan_2.wav", kEnemies);
    Is("sound\\chars\\vampires_newset\\v_hit_1.wav", kEnemies);
    Is("sound\\chars\\common\\vampires_newset\\v_hit_2.wav", kEnemies);
    Is("sound\\chars\\common\\vamp_scream_1.wav", kEnemies);
    Is("sound\\chars\\common\\lamia_hiss_3.wav", kEnemies);
    Is("dialogue\\gen_dialogue.rpe:hgh901", kEnemies);
    Is("dialogue\\gen_dialogue.rpe:ajx850", kEnemies);
    // Buffy's grunts: her lines from 850 in the general dialogue file, and only there
    Is("dialogue\\gen_dialogue.rpe:bfy964", kGrunts);
    Is("dialogue\\gen_dialogue.rpe:bfy850", kGrunts);
    Is("dialogue\\gen_dialogue.rpe:bfy849", kNone);
    Is("dialogue\\gen_dialogue.rpe:hgh849", kNone);
    Is("dialogue\\g00_dialogue.rpe:bfy964", kNone);
    Is("dialogue\\g00_dialogue.rpe:gls065", kNone);
    Is("sound\\chars\\buffy_vocals\\gellar_fight_sounds\\gellar_grunt_1.wav", kNone);
    // footsteps and cloth
    Is("sound\\chars\\common\\footsteps\\feet_cement\\ft_cmnt_run4.wav", kFootsteps);
    Is("sound\\chars\\common\\cloth\\cloth_rustle_1.wav", kFootsteps);
    Is("sound\\chars\\common\\bvs_cloth_2.wav", kFootsteps);
    Is("sound\\chars\\common\\creature_big_step_1.wav", kFootsteps);
    // water, animals
    Is("sound\\environment\\industrial_ambient\\drip_hrd_1.wav", kWater);
    Is("sound\\environment\\outdoor_ambient\\e_wtrlap1_sfx.wav", kWater);
    Is("sound\\environment\\outdoor_ambient\\wtr_laps_quiet .wav", kWater);
    Is("sound\\environment\\weather\\rain_mtl.wav", kWater);
    Is("sound\\environment\\weather\\e_wind_sfx_caveb1.wav", kAmbience);
    Is("sound\\environment\\outdoor_ambient\\owl_hoot1.wav", kAnimals);
    Is("sound\\environment\\outdoor_ambient\\cricts_lite_1.wav", kAnimals);
    Is("sound\\environment\\outdoor_ambient\\dog_dstnt_01.wav", kAnimals);
    Is("sound\\environment\\outdoor_ambient\\fly_3.wav", kAnimals);
    Is("sound\\environment\\creatures\\rats_sniff_2.wav", kAnimals);
    Is("sound\\environment\\creatures\\anything.wav", kAnimals);
    // ambience: the rest of environment (room tones, weather, fires, crowds, doors, fx), and the flames in chars\common
    Is("sound\\environment\\indoor_ambient\\room_tone_1.wav", kAmbience);
    Is("sound\\environment\\fires\\fire_large.wav", kAmbience);
    Is("sound\\environment\\crowds\\crwd_bar_1.wav", kAmbience);
    Is("sound\\environment\\doors\\dr_creak_b_1.wav", kAmbience);
    Is("sound\\environment\\fx_sounds\\zap_1.wav", kAmbience);
    Is("sound\\chars\\common\\flames_3.wav", kAmbience);
    Is("sound\\chars\\common\\im_on_fire1.wav", kAmbience);
    // in no group: weapons and hits, the interface, music, the loose files nobody sorted
    Is("sound\\chars\\common\\weapons\\stake_hit_1.wav", kNone);
    Is("sound\\chars\\common\\impacts\\punch_1.wav", kNone);
    Is("sound\\chars\\common\\bvs_swish_1.wav", kNone);
    Is("sound\\chars\\common\\bvs_punch_3.wav", kNone);
    Is("sound\\chars\\common\\crash_1.wav", kNone);
    Is("sound\\chars\\common\\blank.wav", kNone);
    Is("sound\\environment\\weapons\\bat_swing.wav", kNone);
    Is("sound\\music\\cemetery.wav", kNone);
    Is("sound\\gui\\mainmenu\\click.wav", kNone);
    Is("", kNone);
    Is("sound", kNone);
    Is("sound\\", kNone);
    // the edges of the words: "bat" at the start of a file name or after a break is an animal, inside a word it is not; "rain" after an underscore is water, inside a word not
    Is("sound\\environment\\outdoor_ambient\\bat_squeak_1.wav", kAnimals);
    Is("sound\\environment\\outdoor_ambient\\wind-bat.wav", kAnimals);
    Is("sound\\environment\\outdoor_ambient\\combat_drums.wav", kAmbience);
    Is("sound\\environment\\outdoor_ambient\\train_far.wav", kAmbience);
    Is("sound\\environment\\outdoor_ambient\\heavy_rain.wav", kWater);
    // the case and the slash do not matter
    Is("SOUND\\Chars\\Common\\Footsteps\\Feet_Cement\\FT_CMNT_RUN4.WAV", kFootsteps);
    Is("sound/chars/common/footsteps/feet_cement/ft_cmnt_run4.wav", kFootsteps);
    Is("Dialogue\\Gen_Dialogue.RPE:BFY900", kGrunts);

    if (argc > 1) {
        std::ifstream f(argv[1]);
        if (!f) {
            std::printf("FAIL  cannot read the names list %s\n", argv[1]);
            return 1;
        }
        std::string line;
        std::getline(f, line);  // the header
        int names = 0, wrong = 0, per[kCount] = {};
        while (std::getline(f, line)) {
            const size_t a = line.find('\t');
            if (a == std::string::npos) continue;
            const size_t b = line.find('\t', a + 1);
            const std::string name = line.substr(0, a), survey = line.substr(a + 1, b == std::string::npos ? b : b - a - 1);
            const Group want = Slider(survey), got = Classify(name);
            names++;
            per[got]++;
            if (got != want) {
                if (++wrong <= 10) std::printf("      %s: the survey says %s (%s), the rules say %s\n", name.c_str(), survey.c_str(), Name(want), Name(got));
            }
        }
        std::string counts;
        for (int g = 0; g < kCount; g++) counts += std::string(g ? ", " : "") + Name(Group(g)) + " " + std::to_string(per[g]);
        Check(names > 3000 && wrong == 0, std::to_string(names) + " names of the disc, each in the group the survey gave it (" + std::to_string(wrong) + " differ; " + counts + ")");
    } else {
        std::printf("skipped: the disc's names (tools/check_sound_groups.sh <sound-names.tsv>, or SOUND_NAMES_TSV)\n");
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
