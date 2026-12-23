#pragma once

#include "common/types.hpp"
#include "game/player_pad.hpp"

#include <cstdint>
#include <string>

// Partners as real game players. The game keeps a table of 32 players; slot 0 is the local
// one. A non-local slot gets a real CPlayerPed through the game's own CreatePlayer, and its input is fed
// by swapping the global pad and the local player's slot around CPlayerPed::ProcessInput (IV-Network's
// context switch), so the game itself animates it: climbing, melee, cover, vehicles. Code outside ProcessInput
// (vehicles, some tasks) asks CPlayerPed::GetPad, hooked to answer with that player's own pad.
// Main (script) thread only. Background: game/signatures/RESEARCH_player_peds_ce_1_2_0_59.md.
namespace ivcoop::game::player_peds {

// Resolves the engine addresses on first use (logged once). False on an unexpected GTAIV.exe.
bool Available();

// Creates game player `slot` (1..31) at `position`. Returns its script ped handle, or 0. `model`: a loaded ped
// model's name, or null for the protagonist. (Never CHANGE_PLAYER_MODEL on these slots: it recreates the ped with the
// flags that make its slot the local player.)
int32_t Create(int slot, const common::Vec3& position, const char* model = nullptr);
void Remove(int slot);
bool Exists(int slot);

// Controls for the slot's next ProcessInput calls (kept until replaced).
void SetPad(int slot, const PadFrame& frame);
// No controls: the slot stops processing input (it stands still) until the next SetPad.
void ClearPad(int slot);
// The local player's controls this frame.
bool ReadLocalPad(PadFrame& out);
// The camera heading (GTA degrees) the game applies to the walking stick of `slot`, 0 = the local player. It is not
// always the script camera's: getting into a car, for one, the two differ.
bool ReadWalkCamera(int slot, float& degrees);

// Diagnostics: ProcessInput calls seen for the slot since it was created.
uint32_t InputCalls(int slot);
// Set after a fault inside the engine: the prototype stays off for this game.
bool Broken();
std::string LastError();

} // namespace ivcoop::game::player_peds
