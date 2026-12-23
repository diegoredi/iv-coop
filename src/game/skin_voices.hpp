#pragma once
// The voice the local player speaks with in each skin (F4). CHANGE_PLAYER_MODEL keeps the protagonist's voice, so
// the bridge sets SET_LOCAL_PLAYER_VOICE (and, for women, SET_LOCAL_PLAYER_PAIN_VOICE) after a skin change.
// Every name below was read from the game's own speech configs: pc/audio/config/speech.dat (loaded in all three
// episodes), TLAD/pc/audio/config/EP1_SPEECH.DAT and TBoGT/pc/audio/config/EP2_SPEECH.DAT. A skin without a voice
// of its own gets a generic voice of its sex rather than a name that may not exist (a wrong name is silence).
#include "common/types.hpp"

#include <array>
#include <cctype>
#include <string_view>

namespace ivcoop::game {

struct SkinVoice {
    std::string_view voice;
    bool female = false;
};

namespace skin_voice_detail {
enum EpisodeMask : uint8_t { kIv = 1, kTlad = 2, kTbogt = 4, kAll = 7 };

struct Entry {
    std::string_view model;
    std::string_view voice;
    uint8_t episodes;
    bool female;
};

// First match for the episode wins (episode-specific lines first).
inline constexpr std::array kVoices{
    // TLAD (EP1_SPEECH.DAT)
    Entry{"IG_ROMAN", "ROMAN", kTlad, false},
    Entry{"IG_JOHNNYBIKER", "JOHNNY_NORMAL_1", kTlad, false},
    Entry{"IG_BILLY", "BILLY", kTlad, false},
    Entry{"IG_JIM_FITZ", "JIM_1", kTlad, false},
    Entry{"IG_TERRY", "TERRY_1", kTlad, false},
    Entry{"IG_CLAY", "CLAY_1", kTlad, false},
    Entry{"IG_MALC", "MALC", kTlad, false},
    Entry{"IG_ASHLEYA", "ASHLEY", kTlad, true},
    Entry{"IG_BRIANJ", "BRIAN", kTlad, false},
    Entry{"IG_EVAN", "EVAN", kTlad, false},
    Entry{"IG_DESEAN", "DESEAN", kTlad, false},
    Entry{"IG_MARTA", "MARTA", kTlad, true},
    Entry{"M_Y_GLOST_01", "M_Y_GLOST_01_FULL_01", kTlad, false},
    Entry{"M_Y_GLOST_02", "M_Y_GLOST_02_FULL_01", kTlad, false},
    Entry{"F_Y_GLOST_01", "F_Y_GLOST_01", kTlad, true},
    Entry{"M_Y_GANGELS_01", "M_Y_GANGELS_01_FULL_01", kTlad, false},
    Entry{"M_Y_GANGELS_02", "M_Y_GANGELS_02_FULL_01", kTlad, false},
    Entry{"M_Y_PRISON", "M_Y_PRISON", kTlad, false},
    // TBoGT (EP2_SPEECH.DAT)
    Entry{"IG_LUIS", "LUIS_NORMAL_1", kTbogt, false},
    Entry{"IG_ARMANDO", "ARMANDO_1", kTbogt, false},
    Entry{"IG_HENRIQUE", "HENRIQUE_1", kTbogt, false},
    Entry{"IG_TONY", "TONY", kTbogt, false},
    Entry{"IG_YUSEF", "YUSUF", kTbogt, false},
    Entry{"IG_ROCCO", "ROCCO", kTbogt, false},
    Entry{"IG_DAISY", "DAISY", kTbogt, true},
    Entry{"IG_MARGOT", "MARGOT", kTbogt, true},
    Entry{"IG_MORI_K", "MORI", kTbogt, false},
    Entry{"IG_TROY", "TROY", kTbogt, false},
    Entry{"IG_DESSIE", "DESSIE", kTbogt, true},
    Entry{"F_Y_HOTCHICK_01", "F_Y_HOTCHICK_01_FULL_01", kTbogt, true},
    Entry{"M_Y_CLUBEURO_01", "M_Y_CLUBEURO_01_FULL_01", kTbogt, false},
    Entry{"M_M_E2MAF_01", "M_M_E2MAF_01_FULL_01", kTbogt, false},
    // All episodes (speech.dat)
    Entry{"IG_ROMAN", "ROMAN_NORMAL_1", kAll, false},
    Entry{"IG_NIKO", "NIKO_NORMAL_1", kAll, false},
    Entry{"IG_BRUCIE", "BRUCIE", kAll, false},
    Entry{"IG_BRUCIE2", "BRUCIE", kAll, false},
    Entry{"IG_LILJACOB", "JACOB_1", kAll, false},
    Entry{"IG_PACKIE_MC", "PACKIE_MCREARY_1", kAll, false},
    Entry{"IG_DWAYNE", "DWAYNE", kAll, false},
    Entry{"IG_PLAYBOY_X", "PLAYBOY", kAll, false},
    Entry{"IG_MICHELLE", "MICHELLE", kAll, true},
    Entry{"IG_MALLORIE", "MALLORIE", kAll, true},
    Entry{"IG_DERRICK_MC", "DERRICK_MCREARY", kAll, false},
    Entry{"IG_BERNIE_CRANE", "BERNIE", kAll, false},
    Entry{"IG_KATEMC", "KATE_MCREARY", kAll, true},
    Entry{"IG_FRANCIS_MC", "M_Y_COP_WHITE", kAll, false},
    Entry{"M_Y_COP", "M_Y_COP_WHITE", kAll, false},
    Entry{"M_M_FATCOP_01", "M_M_FATCOP_01_WHITE", kAll, false},
    Entry{"M_Y_SWAT", "M_Y_SWAT_WHITE", kAll, false},
    Entry{"M_Y_FIREMAN", "M_Y_FIREMAN_WHITE", kAll, false},
    Entry{"M_Y_PMEDIC", "M_Y_PMEDIC_BLACK", kAll, false},
    Entry{"M_M_TAXIDRIVER", "M_M_TAXIDRIVER", kAll, false},
    Entry{"M_Y_GMAF_HI_01", "M_Y_GMAF_HI_01_FULL_01", kAll, false},
    Entry{"M_Y_GRUS_LO_01", "M_Y_GRUS_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GJAM_LO_01", "M_Y_GJAM_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GAFR_HI_01", "M_Y_GAFR_HI_01_FULL_01", kAll, false},
    Entry{"M_Y_GLAT_HI_01", "M_Y_GLAT_HI_01_FULL_01", kAll, false},
    Entry{"M_Y_GKOR_LO_01", "M_Y_GKOR_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GTRI_LO_01", "M_Y_GTRI_LO_01_FULL_01", kAll, false},
    // No voice of their own in the game's list: Isaac Roth and the third Jamaican borrow a similar one.
    Entry{"IG_ISAAC", "M_O_HASID_01", kAll, false},
    Entry{"M_Y_HASID_01", "M_Y_HASID_01", kAll, false},
    Entry{"M_O_HASID_01", "M_O_HASID_01", kAll, false},
    Entry{"M_Y_GMAF_HI_02", "M_Y_GMAF_HI_02_FULL_01", kAll, false},
    Entry{"M_Y_GMAF_LO_01", "M_Y_GMAF_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GMAF_LO_02", "M_Y_GMAF_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GRUS_LO_02", "M_Y_GRUS_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GRUS_HI_02", "M_Y_GRUS_HI_02_FULL_01", kAll, false},
    Entry{"M_O_GRUS_HI_01", "M_O_GRUS_HI_01_FULL_01", kAll, false},
    Entry{"M_Y_GRU2_LO_01", "M_Y_GRU2_LO_01_FULL_01", kAll, false},
    Entry{"M_M_GRU2_LO_02", "M_M_GRU2_LO_02_FULL_01", kAll, false},
    Entry{"M_M_GRU2_HI_01", "M_M_GRU2_HI_01_FULL_01", kAll, false},
    Entry{"M_M_GRU2_HI_02", "M_M_GRU2_HI_02_FULL_01", kAll, false},
    Entry{"M_Y_GJAM_LO_02", "M_Y_GJAM_LO_02_FULL_01", kAll, false},
    Entry{"M_M_GJAM_HI_01", "M_M_GJAM_HI_01_FULL_01", kAll, false},
    Entry{"M_M_GJAM_HI_02", "M_M_GJAM_HI_02_FULL_01", kAll, false},
    Entry{"M_M_GJAM_HI_03", "M_M_GJAM_HI_01_FULL_01", kAll, false},
    Entry{"M_Y_GAFR_HI_02", "M_Y_GAFR_HI_02_FULL_01", kAll, false},
    Entry{"M_Y_GAFR_LO_01", "M_Y_GAFR_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GAFR_LO_02", "M_Y_GAFR_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GLAT_HI_02", "M_Y_GLAT_HI_02_FULL_01", kAll, false},
    Entry{"M_Y_GLAT_LO_01", "M_Y_GLAT_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GLAT_LO_02", "M_Y_GLAT_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GKOR_LO_02", "M_Y_GKOR_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GTRI_LO_02", "M_Y_GTRI_LO_02_FULL_01", kAll, false},
    Entry{"M_M_GTRI_HI_01", "M_M_GTRI_HI_01_FULL_01", kAll, false},
    Entry{"M_M_GTRI_HI_02", "M_M_GTRI_HI_02_FULL_01", kAll, false},
    Entry{"M_Y_GIRI_LO_01", "M_Y_GIRI_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GIRI_LO_02", "M_Y_GIRI_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GIRI_LO_03", "M_Y_GIRI_LO_03_FULL_01", kAll, false},
    Entry{"M_Y_GALB_LO_01", "M_Y_GALB_LO_01_FULL_01", kAll, false},
    Entry{"M_Y_GALB_LO_02", "M_Y_GALB_LO_02_FULL_01", kAll, false},
    Entry{"M_Y_GALB_LO_03", "M_Y_GALB_LO_03_FULL_01", kAll, false},
    Entry{"M_Y_GALB_LO_04", "M_Y_GALB_LO_04_FULL_01", kAll, false},
    Entry{"M_Y_BUSINESS_01", "M_Y_BUSINESS_01", kAll, false},
    Entry{"F_Y_BUSINESS_01", "F_Y_BUSINESS_01", kAll, true},
    Entry{"M_Y_CONSTRUCT_01", "M_Y_CONSTRUCT_01", kAll, false},
    Entry{"F_Y_NURSE", "F_Y_NURSE", kAll, true},
    Entry{"M_M_SECURITYMAN", "M_M_SECURITYMAN", kAll, false},
};

// Women among the skins without a table line (F_ models are women).
inline constexpr std::array<std::string_view, 1> kOtherWomen{"F_Y_MULTIPLAYER"};

inline bool SameName(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

inline uint8_t MaskOf(common::Episode episode) {
    switch (episode) {
        case common::Episode::IV: return kIv;
        case common::Episode::TLAD: return kTlad;
        case common::Episode::TBoGT: return kTbogt;
        default: return 0;
    }
}
} // namespace skin_voice_detail

inline constexpr std::string_view kGenericMaleVoice = "M_Y_BUSINESS_01";
inline constexpr std::string_view kGenericFemaleVoice = "F_Y_BUSINESS_01";
inline constexpr std::string_view kMalePainVoice = "PAIN_MALE_01";
inline constexpr std::string_view kFemalePainVoice = "PAIN_FEMALE_01";

// The episode's protagonist (skin PLAYER): his own voice back.
inline std::string_view ProtagonistVoice(common::Episode episode) {
    switch (episode) {
        case common::Episode::TLAD: return "JOHNNY_NORMAL_1";
        case common::Episode::TBoGT: return "LUIS_NORMAL_1";
        default: return "NIKO_NORMAL_1";
    }
}

inline SkinVoice VoiceForSkin(std::string_view model, common::Episode episode) {
    using namespace skin_voice_detail;
    if (SameName(model, "PLAYER")) return {ProtagonistVoice(episode), false};
    const uint8_t mask = MaskOf(episode);
    for (const auto& e : kVoices) {
        if ((e.episodes & mask) != 0 && SameName(e.model, model)) return {e.voice, e.female};
    }
    bool female = model.size() > 2 && (model[0] == 'F' || model[0] == 'f') && model[1] == '_';
    for (const auto w : kOtherWomen) female = female || SameName(w, model);
    for (const auto& e : kVoices) female = female || (e.female && SameName(e.model, model)); // another episode's line
    return {female ? kGenericFemaleVoice : kGenericMaleVoice, female};
}

} // namespace ivcoop::game
