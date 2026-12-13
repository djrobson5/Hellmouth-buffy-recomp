#pragma once
#include <vector>

#include "app/app.h"

// The player's sound sliders (issue #15): [audio] enemies_volume, grunts_volume, footsteps_volume, water_volume, animals_volume and
// ambience_volume, each 0 to 100 % in steps of 10, 100 as the game plays it, listed in the F10 menu right after Volume and in the settings
// file and not in a launcher (cfg::Desc::menu_only). sound_groups.cpp puts each sound the game starts into one of the six groups by its name
// (sound_group_rules.h) and gives the mixer (xdk/sound_groups.h) each group's gain.
namespace sound_groups {

// the six settings, for GameInfo::options (listed after audio.volume, menu only), and the keys of them the menu changes while playing
std::vector<app::Option> Options();
std::vector<const char*> LiveSettings();

// GameInfo::init, after the settings are read: the gains the settings hold are given to the mixer
void Init();
// GameInfo::setting_changed: the menu changed a setting, at once
void Changed(const cfg::Desc& d);

}  // namespace sound_groups
