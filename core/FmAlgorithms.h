// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - the SY77's FM algorithms: choosing one rewires an FM element's six operators, as the SY77's
// "Algorithm" job does. The SY77 keeps the wiring in each operator (input sources, the register it stores to, the
// accumulator flags) next to the algorithm number, and lets you change feedback routings on top; Evenkeel plays the
// wiring. 25 algorithms are wired the way they appear most often on real SY77 disks, the other 20 from Yamaha's
// algorithm chart (FM Element Edit Reference); all 45 match the chart.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace evk {

bool algorithmKnown(int number);                 // 1-45
int algorithmsKnown();                           // how many of the 45
std::string algorithmSummary(int number);        // "6>5, 4>3, 2>1; out 5 3 1" ("" when unknown)
std::vector<int> algorithmCarriers(int number);  // the operators it sends to the output (empty when unknown)

// Rewires an FM element (313 bytes, disk packing) for `number`: the algorithm number, every operator's input sources,
// register and accumulator flags, and the output level correction of the carriers. Input levels stay where an input
// stays; a new modulation input starts at 7, a new feedback, sample or noise input at 0. False when unknown.
bool applyAlgorithm(uint8_t* element, int number);

} // namespace evk
