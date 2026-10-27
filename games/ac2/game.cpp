// Assassin's Creed II (Mac, 1.0.1): what the common port code needs to know
// about it (games/common/game.h).
#include "game.h"

namespace ac2 {
void install_pc_data_support();  // pc_data.cpp
}

const game::Info game::kInfo = {
    .id = "ac2",
    .title = "Assassin's Creed II",
    .app_env = "AC2_APP",
    .app_name = "Assassin's Creed 2.app",
    .default_app = "../steam_depot/33362_5/Assassin's Creed 2.app",
    .saves = "saves",
    .pad_proxy_selected = 0x54c,
    .start = ac2::install_pc_data_support,
};
