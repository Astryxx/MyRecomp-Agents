#pragma once
// Wii Remote + Nunchuk motion data made from the PC's controls (motion.cpp): sensor bar
// dots for the pointer, accelerometers with shakes, the Nunchuk stick.
#include <cstdint>

// Advances shakes by dt seconds of remote time (one call per WPAD sample).
void Motion_Step(float dt);
// Fills the motion fields of a WPADStatus at guest address st: the accelerometer and the
// four DPD objects (sensor bar dots, only while dpd is on and the pointer is valid).
void Motion_WriteRemote(uint32_t st, bool dpd);
// Fills the Nunchuk block of a WPADFSStatus (formats 3..5) at guest address st.
void Motion_WriteNunchuk(uint32_t st);
// A real Wii Remote's camera sees at least one sensor bar dot.
struct RealRemoteState;
bool Motion_RealDotsSeen(const RealRemoteState& r);
// Counts per 1 g, as WPADGetAccGravityUnit reports it
constexpr int kMotionGravity = 100;
