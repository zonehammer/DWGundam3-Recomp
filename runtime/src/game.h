// Which game this runtime is built for. The runtime started as the WET recomp
// and was carried over to Conan, Fight Night Champion, Dark Sector, Fracture,
// then Stranglehold (JWSH), then Lost Planet 2 (LP2), then Dynasty Warriors: Gundam 3 (DWG3); each game's hooks (guest functions overridden by address, its
// globals) are compiled only for that game: an override at another game's
// address would replace an unrelated function.
#pragma once
#define GAME_WET 0
#define GAME_CONAN 0
#define GAME_FNC 0
#define GAME_DS 0
#define GAME_FR 0
#define GAME_JWSH 0
#define GAME_LP2 0
#define GAME_DWG3 1
