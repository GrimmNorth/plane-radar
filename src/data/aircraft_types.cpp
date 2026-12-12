#include "data/aircraft_types.h"

#include <cstddef>
#include <cstring>

namespace data {
namespace {

struct TypeName {
  char code[5];
  const char* name;
};

// The common types you see overhead: airliners, regionals, business jets,
// light aircraft, helicopters and the usual military types. Names are kept
// short so they fit on the plane info card.
const TypeName kTypes[] = {
    // Airbus
    {"A306", "Airbus A300-600"}, {"A310", "Airbus A310"},
    {"A318", "Airbus A318"}, {"A319", "Airbus A319"},
    {"A320", "Airbus A320"}, {"A321", "Airbus A321"},
    {"A19N", "Airbus A319neo"}, {"A20N", "Airbus A320neo"},
    {"A21N", "Airbus A321neo"}, {"A332", "Airbus A330-200"},
    {"A333", "Airbus A330-300"}, {"A338", "Airbus A330-800"},
    {"A339", "Airbus A330-900"}, {"A342", "Airbus A340-200"},
    {"A343", "Airbus A340-300"}, {"A345", "Airbus A340-500"},
    {"A346", "Airbus A340-600"}, {"A359", "Airbus A350-900"},
    {"A35K", "Airbus A350-1000"}, {"A388", "Airbus A380-800"},
    {"A3ST", "Airbus Beluga"}, {"A337", "Airbus BelugaXL"},
    {"BCS1", "Airbus A220-100"}, {"BCS3", "Airbus A220-300"},
    // Boeing
    {"B712", "Boeing 717"}, {"B703", "Boeing 707"},
    {"B722", "Boeing 727-200"}, {"B732", "Boeing 737-200"},
    {"B733", "Boeing 737-300"}, {"B734", "Boeing 737-400"},
    {"B735", "Boeing 737-500"}, {"B736", "Boeing 737-600"},
    {"B737", "Boeing 737-700"}, {"B738", "Boeing 737-800"},
    {"B739", "Boeing 737-900"}, {"B37M", "Boeing 737 MAX 7"},
    {"B38M", "Boeing 737 MAX 8"}, {"B39M", "Boeing 737 MAX 9"},
    {"B3XM", "Boeing 737 MAX 10"}, {"B741", "Boeing 747-100"},
    {"B742", "Boeing 747-200"}, {"B743", "Boeing 747-300"},
    {"B744", "Boeing 747-400"}, {"B748", "Boeing 747-8"},
    {"B752", "Boeing 757-200"}, {"B753", "Boeing 757-300"},
    {"B762", "Boeing 767-200"}, {"B763", "Boeing 767-300"},
    {"B764", "Boeing 767-400"}, {"B772", "Boeing 777-200"},
    {"B77L", "Boeing 777-200LR"}, {"B773", "Boeing 777-300"},
    {"B77W", "Boeing 777-300ER"}, {"B778", "Boeing 777-8"},
    {"B779", "Boeing 777-9"}, {"B788", "Boeing 787-8"},
    {"B789", "Boeing 787-9"}, {"B78X", "Boeing 787-10"},
    {"MD11", "McDonnell MD-11"}, {"MD82", "McDonnell MD-82"},
    {"MD83", "McDonnell MD-83"}, {"MD88", "McDonnell MD-88"},
    {"MD90", "McDonnell MD-90"}, {"DC10", "McDonnell DC-10"},
    // Regional jets and turboprops
    {"E135", "Embraer ERJ-135"}, {"E145", "Embraer ERJ-145"},
    {"E170", "Embraer E170"}, {"E175", "Embraer E175"},
    {"E75L", "Embraer E175"}, {"E75S", "Embraer E175"},
    {"E190", "Embraer E190"}, {"E195", "Embraer E195"},
    {"E290", "Embraer E190-E2"}, {"E295", "Embraer E195-E2"},
    {"CRJ1", "Bombardier CRJ100"}, {"CRJ2", "Bombardier CRJ200"},
    {"CRJ7", "Bombardier CRJ700"}, {"CRJ9", "Bombardier CRJ900"},
    {"CRJX", "Bombardier CRJ1000"}, {"B461", "BAe 146-100"},
    {"B462", "BAe 146-200"}, {"B463", "BAe 146-300"},
    {"F100", "Fokker 100"}, {"F70", "Fokker 70"}, {"F50", "Fokker 50"},
    {"DH8A", "Dash 8-100"}, {"DH8B", "Dash 8-200"},
    {"DH8C", "Dash 8-300"}, {"DH8D", "Dash 8 Q400"},
    {"AT43", "ATR 42-300"}, {"AT45", "ATR 42-500"}, {"AT46", "ATR 42-600"},
    {"AT72", "ATR 72-200"}, {"AT75", "ATR 72-500"}, {"AT76", "ATR 72-600"},
    {"SF34", "Saab 340"}, {"SB20", "Saab 2000"}, {"JS31", "Jetstream 31"},
    {"JS32", "Jetstream 32"}, {"JS41", "Jetstream 41"},
    {"B190", "Beechcraft 1900"}, {"SW4", "Fairchild Metro"},
    {"E120", "Embraer Brasilia"}, {"SU95", "Sukhoi Superjet"},
    {"C919", "COMAC C919"}, {"A124", "Antonov An-124"},
    {"A225", "Antonov An-225"}, {"AN12", "Antonov An-12"},
    {"AN26", "Antonov An-26"}, {"IL76", "Ilyushin Il-76"},
    {"IL96", "Ilyushin Il-96"}, {"T154", "Tupolev Tu-154"},
    // Business jets
    {"C25A", "Citation CJ2"}, {"C25B", "Citation CJ3"},
    {"C25C", "Citation CJ4"}, {"C510", "Citation Mustang"},
    {"C525", "Citation CJ1"}, {"C550", "Citation II"},
    {"C560", "Citation V"}, {"C56X", "Citation Excel"},
    {"C680", "Citation Sovereign"}, {"C68A", "Citation Latitude"},
    {"C700", "Citation Longitude"}, {"C750", "Citation X"},
    {"CL30", "Challenger 300"}, {"CL35", "Challenger 350"},
    {"CL60", "Challenger 600"}, {"GL5T", "Global 5000"},
    {"GLEX", "Global Express"}, {"GL7T", "Global 7500"},
    {"GLF2", "Gulfstream II"}, {"GLF3", "Gulfstream III"},
    {"GLF4", "Gulfstream IV"}, {"GLF5", "Gulfstream V"},
    {"GLF6", "Gulfstream G650"}, {"GALX", "Gulfstream G200"},
    {"G280", "Gulfstream G280"}, {"FA50", "Falcon 50"},
    {"FA7X", "Falcon 7X"}, {"FA8X", "Falcon 8X"}, {"F2TH", "Falcon 2000"},
    {"F900", "Falcon 900"}, {"H25B", "Hawker 800"}, {"H25C", "Hawker 1000"},
    {"LJ35", "Learjet 35"}, {"LJ45", "Learjet 45"}, {"LJ60", "Learjet 60"},
    {"LJ75", "Learjet 75"}, {"E50P", "Phenom 100"}, {"E55P", "Phenom 300"},
    {"E545", "Legacy 450"}, {"E550", "Legacy 500"}, {"E35L", "Legacy 600"},
    {"HDJT", "HondaJet"}, {"EA50", "Eclipse 500"}, {"PRM1", "Premier I"},
    {"PC24", "Pilatus PC-24"}, {"BE40", "Beechjet 400"},
    // Turboprops and light aircraft
    {"PC12", "Pilatus PC-12"}, {"C208", "Cessna Caravan"},
    {"BE20", "King Air 200"}, {"B350", "King Air 350"},
    {"BE9L", "King Air 90"}, {"BE99", "Beechcraft 99"},
    {"TBM7", "TBM 700"}, {"TBM8", "TBM 850"}, {"TBM9", "TBM 900"},
    {"C150", "Cessna 150"}, {"C152", "Cessna 152"}, {"C172", "Cessna 172"},
    {"C177", "Cessna 177"}, {"C180", "Cessna 180"}, {"C182", "Cessna 182"},
    {"C206", "Cessna 206"}, {"C210", "Cessna 210"}, {"C310", "Cessna 310"},
    {"C340", "Cessna 340"}, {"C421", "Cessna 421"}, {"C441", "Cessna 441"},
    {"P28A", "Piper Cherokee"}, {"PA28", "Piper Cherokee"},
    {"P28R", "Piper Arrow"}, {"PA32", "Piper Cherokee Six"},
    {"P32R", "Piper Lance"}, {"PA34", "Piper Seneca"},
    {"PA44", "Piper Seminole"}, {"PA46", "Piper Malibu"},
    {"SR20", "Cirrus SR20"}, {"SR22", "Cirrus SR22"},
    {"S22T", "Cirrus SR22T"}, {"DA40", "Diamond DA40"},
    {"DA42", "Diamond DA42"}, {"DA62", "Diamond DA62"},
    {"BE33", "Bonanza 33"}, {"BE35", "Bonanza 35"}, {"BE36", "Bonanza 36"},
    {"BE55", "Baron 55"}, {"BE58", "Baron 58"}, {"M20P", "Mooney M20"},
    {"AA5", "Grumman Tiger"}, {"RV7", "Van's RV-7"}, {"RV8", "Van's RV-8"},
    // Helicopters
    {"R22", "Robinson R22"}, {"R44", "Robinson R44"}, {"R66", "Robinson R66"},
    {"EC20", "Eurocopter EC120"}, {"EC30", "Eurocopter EC130"},
    {"EC35", "Eurocopter EC135"}, {"EC45", "Eurocopter EC145"},
    {"EC55", "Eurocopter EC155"}, {"EC75", "Airbus H175"},
    {"H160", "Airbus H160"}, {"AS50", "Eurocopter AS350"},
    {"AS55", "Eurocopter AS355"}, {"AS65", "Eurocopter AS365"},
    {"A109", "Agusta A109"}, {"A139", "AgustaWestland AW139"},
    {"A169", "AgustaWestland AW169"}, {"A189", "AgustaWestland AW189"},
    {"B06", "Bell 206"}, {"B407", "Bell 407"}, {"B412", "Bell 412"},
    {"B429", "Bell 429"}, {"S76", "Sikorsky S-76"}, {"S92", "Sikorsky S-92"},
    // Military
    {"C130", "C-130 Hercules"}, {"C30J", "C-130J Hercules"},
    {"C17", "C-17 Globemaster"}, {"C5M", "C-5M Galaxy"},
    {"A400", "Airbus A400M"}, {"K35R", "KC-135 Stratotanker"},
    {"KC10", "KC-10 Extender"},
    {"E3TF", "E-3 Sentry"}, {"E3CF", "E-3 Sentry"}, {"P8", "P-8 Poseidon"},
    {"B52", "B-52 Stratofortress"}, {"B1", "B-1B Lancer"},
    {"F16", "F-16 Falcon"}, {"F15", "F-15 Eagle"}, {"F35", "F-35 Lightning"},
    {"EUFI", "Eurofighter Typhoon"}, {"TORN", "Panavia Tornado"},
    {"HAWK", "BAE Hawk"}, {"TEX2", "T-6 Texan II"}, {"T38", "T-38 Talon"},
    {"PC21", "Pilatus PC-21"}, {"PC9", "Pilatus PC-9"}, {"TUCA", "Tucano"},
    {"H47", "CH-47 Chinook"}, {"H60", "UH-60 Black Hawk"},
    {"H64", "AH-64 Apache"}, {"V22", "V-22 Osprey"}, {"NH90", "NH90"},
    {"EH10", "AW101 Merlin"}, {"LYNX", "Westland Lynx"},
};

}  // namespace

const char* aircraftTypeName(const char* icao) {
  if (icao == nullptr || icao[0] == '\0') return nullptr;
  for (const TypeName& t : kTypes) {
    if (strncmp(t.code, icao, sizeof(t.code)) == 0) return t.name;
  }
  return nullptr;
}

}  // namespace data
