#include "data/airline_colors.h"

#include <cstring>

namespace data {
namespace {

struct Entry {
  char code[4];
  uint8_t count;
  uint8_t rgb[3][3];
};

// Brand colours from brandcolorcode.com (and a few airline sources), up to
// three per airline, main colour first. They're the airlines' brand colours,
// which are usually but not always what the tail wears. A colour that isn't
// known is left out rather than guessed. Keep it sorted by code.
constexpr Entry kEntries[] = {
    {"AAL", 3, {{0, 120, 210}, {165, 181, 190}, {222, 27, 35}}},  // American Airlines
    {"AAR", 2, {{227, 6, 19}, {70, 74, 76}, {0, 0, 0}}},  // Asiana Airlines
    {"AAY", 3, {{1, 87, 155}, {244, 129, 32}, {251, 206, 32}}},  // Allegiant Air
    {"ABY", 2, {{255, 0, 65}, {255, 255, 255}, {0, 0, 0}}},  // Air Arabia
    {"ACA", 2, {{240, 20, 40}, {0, 0, 0}, {0, 0, 0}}},  // Air Canada
    {"AEE", 2, {{0, 33, 122}, {148, 170, 203}, {0, 0, 0}}},  // Aegean Airlines
    {"AFR", 3, {{0, 33, 87}, {255, 255, 255}, {247, 29, 37}}},  // Air France
    {"AIC", 2, {{218, 14, 41}, {254, 217, 160}, {0, 0, 0}}},  // Air India
    {"AIQ", 2, {{227, 37, 38}, {255, 255, 255}, {0, 0, 0}}},  // Thai AirAsia
    {"ALK", 3, {{1, 116, 47}, {220, 0, 28}, {15, 30, 125}}},  // SriLankan Airlines
    {"ANA", 2, {{11, 49, 143}, {0, 163, 230}, {0, 0, 0}}},  // All Nippon Airways
    {"ANZ", 1, {{35, 31, 32}, {0, 0, 0}, {0, 0, 0}}},  // Air New Zealand
    {"ASA", 2, {{1, 66, 106}, {255, 255, 255}, {0, 0, 0}}},  // Alaska Airlines
    {"AUA", 2, {{215, 33, 27}, {147, 40, 43}, {0, 0, 0}}},  // Austrian Airlines
    {"AVA", 1, {{255, 0, 0}, {0, 0, 0}, {0, 0, 0}}},  // Avianca
    {"AXB", 2, {{216, 35, 61}, {255, 100, 35}, {0, 0, 0}}},  // Air India Express
    {"AXM", 2, {{227, 37, 38}, {255, 255, 255}, {0, 0, 0}}},  // AirAsia
    {"BAW", 3, {{1, 41, 92}, {235, 34, 38}, {255, 255, 255}}},  // British Airways (white last so it does not read as a tricolour)
    {"BCS", 2, {{255, 204, 0}, {212, 5, 17}, {0, 0, 0}}},  // European Air Transport (DHL)
    {"BEL", 2, {{5, 20, 70}, {229, 0, 43}, {0, 0, 0}}},  // Brussels Airlines
    {"CAL", 2, {{23, 42, 84}, {169, 1, 34}, {0, 0, 0}}},  // China Airlines
    {"CCA", 2, {{237, 28, 36}, {0, 0, 0}, {0, 0, 0}}},  // Air China
    {"CEB", 3, {{24, 117, 186}, {21, 167, 224}, {17, 149, 132}}},  // Cebu Pacific
    {"CES", 2, {{229, 0, 0}, {0, 34, 127}, {0, 0, 0}}},  // China Eastern Airlines
    {"CFE", 3, {{1, 41, 92}, {235, 34, 38}, {255, 255, 255}}},  // BA CityFlyer (British Airways colours)
    {"CFG", 2, {{248, 172, 0}, {78, 74, 71}, {0, 0, 0}}},  // Condor
    {"CHH", 1, {{228, 4, 20}, {0, 0, 0}, {0, 0, 0}}},  // Hainan Airlines
    {"CMP", 1, {{0, 96, 169}, {0, 0, 0}, {0, 0, 0}}},  // Copa Airlines
    {"CPA", 1, {{0, 93, 99}, {0, 0, 0}, {0, 0, 0}}},  // Cathay Pacific
    {"CSN", 2, {{4, 148, 212}, {236, 29, 45}, {0, 0, 0}}},  // China Southern Airlines
    {"DAL", 3, {{227, 19, 44}, {255, 255, 255}, {0, 50, 104}}},  // Delta Air Lines
    {"DHK", 2, {{255, 204, 0}, {212, 5, 17}, {0, 0, 0}}},  // DHL Air UK
    {"DHX", 2, {{255, 204, 0}, {212, 5, 17}, {0, 0, 0}}},  // DHL Aviation
    {"DLH", 2, {{5, 22, 77}, {255, 173, 0}, {0, 0, 0}}},  // Lufthansa
    {"EIN", 2, {{0, 100, 114}, {130, 195, 65}, {0, 0, 0}}},  // Aer Lingus
    {"EJU", 2, {{255, 94, 0}, {255, 255, 255}, {0, 0, 0}}},  // easyJet Europe
    {"ELY", 2, {{19, 17, 55}, {145, 137, 120}, {0, 0, 0}}},  // El Al
    {"ETD", 1, {{196, 146, 27}, {0, 0, 0}, {0, 0, 0}}},  // Etihad Airways
    {"ETH", 3, {{197, 37, 40}, {94, 143, 77}, {255, 201, 45}}},  // Ethiopian Airlines
    {"EVA", 2, {{0, 166, 79}, {240, 69, 28}, {0, 0, 0}}},  // EVA Air
    {"EWG", 2, {{180, 23, 94}, {8, 155, 201}, {0, 0, 0}}},  // Eurowings
    {"EXS", 1, {{239, 65, 56}, {0, 0, 0}, {0, 0, 0}}},  // Jet2
    {"EZS", 2, {{255, 94, 0}, {255, 255, 255}, {0, 0, 0}}},  // easyJet Switzerland
    {"EZY", 2, {{255, 94, 0}, {255, 255, 255}, {0, 0, 0}}},  // easyJet
    {"FDB", 2, {{255, 130, 0}, {0, 100, 150}, {0, 0, 0}}},  // flydubai
    {"FDX", 2, {{102, 0, 153}, {255, 102, 0}, {0, 0, 0}}},  // FedEx
    {"FFT", 2, {{15, 103, 68}, {154, 155, 156}, {0, 0, 0}}},  // Frontier Airlines
    {"FIN", 1, {{4, 8, 66}, {0, 0, 0}, {0, 0, 0}}},  // Finnair
    {"GFA", 2, {{161, 143, 99}, {20, 20, 31}, {0, 0, 0}}},  // Gulf Air
    {"GIA", 2, {{32, 45, 92}, {53, 142, 157}, {0, 0, 0}}},  // Garuda Indonesia
    {"HAL", 3, {{75, 45, 137}, {206, 12, 136}, {249, 66, 58}}},  // Hawaiian Airlines
    {"HVN", 2, {{4, 108, 132}, {219, 163, 20}, {0, 0, 0}}},  // Vietnam Airlines
    {"IBE", 2, {{177, 28, 37}, {250, 205, 8}, {0, 0, 0}}},  // Iberia
    {"ICE", 2, {{0, 58, 123}, {252, 175, 23}, {0, 0, 0}}},  // Icelandair
    {"IGO", 1, {{0, 27, 148}, {0, 0, 0}, {0, 0, 0}}},  // IndiGo
    {"ITY", 3, {{1, 113, 207}, {190, 33, 12}, {255, 255, 255}}},  // ITA Airways (white last, not a tricolour)
    {"JAL", 2, {{204, 0, 0}, {0, 0, 0}, {0, 0, 0}}},  // Japan Airlines
    {"JBU", 1, {{0, 32, 91}, {0, 0, 0}, {0, 0, 0}}},  // JetBlue
    {"JST", 2, {{255, 81, 21}, {0, 0, 0}, {0, 0, 0}}},  // Jetstar
    {"KAC", 2, {{28, 40, 91}, {255, 255, 255}, {0, 0, 0}}},  // Kuwait Airways
    {"KAL", 3, {{21, 77, 158}, {255, 255, 255}, {238, 18, 41}}},  // Korean Air
    {"KLM", 1, {{0, 161, 228}, {0, 0, 0}, {0, 0, 0}}},  // KLM
    {"KNE", 1, {{0, 183, 172}, {0, 0, 0}, {0, 0, 0}}},  // flynas
    {"LOG", 2, {{218, 41, 28}, {51, 51, 51}, {0, 0, 0}}},  // Loganair (red and dark grey from their logo)
    {"LOT", 1, {{37, 38, 104}, {0, 0, 0}, {0, 0, 0}}},  // LOT Polish Airlines
    {"MAS", 2, {{0, 43, 92}, {237, 28, 35}, {0, 0, 0}}},  // Malaysia Airlines
    {"MSR", 1, {{0, 38, 93}, {0, 0, 0}, {0, 0, 0}}},  // EgyptAir
    {"NAX", 1, {{235, 3, 36}, {0, 0, 0}, {0, 0, 0}}},  // Norwegian
    {"NKS", 2, {{255, 236, 0}, {0, 0, 0}, {0, 0, 0}}},  // Spirit Airlines
    {"OMA", 2, {{180, 151, 90}, {167, 169, 172}, {0, 0, 0}}},  // Oman Air
    {"PAL", 3, {{0, 31, 96}, {238, 42, 41}, {255, 204, 5}}},  // Philippine Airlines
    {"PGT", 1, {{220, 44, 43}, {0, 0, 0}, {0, 0, 0}}},  // Pegasus Airlines
    {"PIA", 2, {{171, 146, 20}, {0, 79, 48}, {0, 0, 0}}},  // Pakistan International Airlines
    {"POE", 2, {{17, 40, 85}, {255, 255, 255}, {0, 0, 0}}},  // Porter Airlines
    {"QFA", 2, {{190, 0, 0}, {255, 255, 255}, {0, 0, 0}}},  // Qantas
    {"QTR", 2, {{102, 0, 51}, {102, 102, 102}, {0, 0, 0}}},  // Qatar Airways
    {"RJA", 2, {{166, 132, 75}, {95, 99, 103}, {0, 0, 0}}},  // Royal Jordanian
    {"RYR", 2, {{7, 54, 146}, {241, 201, 49}, {0, 0, 0}}},  // Ryanair (blue and harp yellow taken from their logo)
    {"SAS", 1, {{43, 48, 135}, {0, 0, 0}, {0, 0, 0}}},  // Scandinavian Airlines
    {"SBI", 2, {{190, 214, 3}, {116, 118, 121}, {0, 0, 0}}},  // S7 Airlines
    {"SCX", 2, {{246, 130, 53}, {3, 68, 132}, {0, 0, 0}}},  // Sun Country Airlines
    {"SEJ", 2, {{237, 27, 35}, {250, 217, 3}, {0, 0, 0}}},  // SpiceJet
    {"SIA", 2, {{29, 72, 134}, {252, 177, 48}, {0, 0, 0}}},  // Singapore Airlines
    {"SVA", 1, {{10, 105, 55}, {0, 0, 0}, {0, 0, 0}}},  // Saudia
    {"SWA", 3, {{48, 76, 178}, {213, 21, 46}, {255, 191, 39}}},  // Southwest Airlines
    {"SWR", 2, {{230, 0, 5}, {255, 255, 255}, {0, 0, 0}}},  // Swiss
    {"TAP", 3, {{70, 164, 26}, {237, 28, 36}, {191, 215, 48}}},  // TAP Air Portugal
    {"TGW", 2, {{255, 233, 2}, {29, 29, 27}, {0, 0, 0}}},  // Scoot
    {"THA", 3, {{55, 14, 98}, {245, 195, 0}, {182, 0, 125}}},  // Thai Airways
    {"THY", 2, {{199, 10, 12}, {255, 255, 255}, {0, 0, 0}}},  // Turkish Airlines
    {"TOM", 2, {{212, 14, 20}, {112, 203, 244}, {0, 0, 0}}},  // TUI Airways (red and light blue from the TUI logo)
    {"TRA", 2, {{0, 214, 108}, {255, 255, 255}, {0, 0, 0}}},  // Transavia
    {"TSC", 2, {{0, 179, 240}, {23, 43, 84}, {0, 0, 0}}},  // Air Transat
    {"TUI", 2, {{212, 14, 20}, {112, 203, 244}, {0, 0, 0}}},  // TUI fly (red and light blue from the TUI logo)
    {"UAE", 2, {{215, 26, 33}, {183, 128, 59}, {0, 0, 0}}},  // Emirates
    {"UAL", 3, {{0, 93, 170}, {255, 255, 255}, {0, 34, 68}}},  // United Airlines
    {"UPS", 2, {{48, 21, 6}, {250, 184, 10}, {0, 0, 0}}},  // UPS
    {"VIR", 2, {{228, 0, 43}, {255, 255, 255}, {0, 0, 0}}},  // Virgin Atlantic
    {"VJC", 2, {{206, 36, 44}, {255, 205, 0}, {0, 0, 0}}},  // VietJet Air
    {"VLG", 2, {{255, 204, 0}, {0, 0, 0}, {0, 0, 0}}},  // Vueling
    {"WJA", 2, {{26, 63, 112}, {0, 170, 166}, {0, 0, 0}}},  // WestJet
    {"WUK", 2, {{211, 0, 127}, {49, 39, 130}, {0, 0, 0}}},  // Wizz Air UK
    {"WZZ", 2, {{211, 0, 127}, {49, 39, 130}, {0, 0, 0}}},  // Wizz Air
    {"XAX", 2, {{227, 37, 38}, {255, 255, 255}, {0, 0, 0}}},  // AirAsia X
};

}  // namespace

const uint8_t (*airlineColors(const char* airline_icao, uint8_t* count))[3] {
  if (airline_icao == nullptr || airline_icao[0] == '\0') return nullptr;
  for (const Entry& e : kEntries) {
    if (strncmp(e.code, airline_icao, 3) == 0 && airline_icao[3] == '\0') {
      *count = e.count;
      return e.rgb;
    }
  }
  return nullptr;
}

}  // namespace data
