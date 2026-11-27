// AliceMod frame signals. The diagnostic stutter probe that lived here is gone (release build); what remains is the
// one signal the mod still uses: whether the game has presented its first frame (the black launch fill waits for it).
#include "Common.hpp"
#include "AliceMod.hpp"

#include <atomic>

namespace AliceMod::Probe
{
	namespace { std::atomic<bool> g_presented{ false }; }

	bool Presented() { return g_presented.load(); }
	void RenderFrame() { g_presented = true; }
}
