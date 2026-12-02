#include "Effects.h"
#include "Menu.h"

#include <fstream>

namespace save { void Install(); }

namespace
{
	// Plain-file breadcrumbs: written (and flushed) at every startup step, independent of spdlog,
	// so if the game ever dies during load the last line shows where.
	// File: <Skyrim>\Data\SKSE\Plugins\SpellHue_boot.txt (the game's working directory is the Skyrim folder)
	void Boot(const char* msg)
	{
		try {
			std::ofstream f("Data\\SKSE\\Plugins\\SpellHue_boot.txt", std::ios::app);
			f << msg << std::endl;
		} catch (...) {
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
	Boot("1 entered SKSEPluginLoad");
	try {
		SKSE::Init(skse);  // also starts the SKSE log (SpellHue.log in the SKSE log folder)
		Boot("2 SKSE::Init done");
		logger::info("SpellHue loaded");

		SKSE::GetMessagingInterface()->RegisterListener([](SKSE::MessagingInterface::Message* m) {
			if (m->type != SKSE::MessagingInterface::kDataLoaded) return;
			try {
				Boot("5 kDataLoaded");
				effects::Install();
				Boot("6 effects installed");
				menus::Install();
				Boot("7 menus installed");
			} catch (const std::exception& e) {
				Boot(e.what());
			} catch (...) {
				Boot("exception in kDataLoaded");
			}
		});
		Boot("3 listener registered");

		save::Install();
		Boot("4 save installed");
	} catch (const std::exception& e) {
		Boot(e.what());
		return false;
	} catch (...) {
		Boot("unknown exception in load");
		return false;
	}
	return true;
}
