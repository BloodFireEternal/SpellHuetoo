#pragma once
#include "PCH.h"
#include <fstream>

// Feature switches read from Data\SKSE\Plugins\SpellHue.ini (lines like "ProjectileHooks=1").
// Lets each risky hook be turned off without rebuilding, which makes crashes easy to isolate.
namespace cfg
{
	inline bool Flag(const std::string& key, bool def)
	{
		static std::map<std::string, bool> values = [] {
			std::map<std::string, bool> m;
			std::ifstream f("Data\\SKSE\\Plugins\\SpellHue.ini");
			std::string line;
			while (std::getline(f, line)) {
				const auto eq = line.find('=');
				if (eq == std::string::npos || line[0] == ';' || line[0] == '#') continue;
				std::string k = line.substr(0, eq), v = line.substr(eq + 1);
				auto trim = [](std::string& s) {
					while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
					while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
				};
				trim(k); trim(v);
				m[k] = (v == "1" || v == "true" || v == "True");
			}
			return m;
		}();
		const auto it = values.find(key);
		const bool on = it == values.end() ? def : it->second;
		logger::info("SpellHue: {} = {}", key, on);
		return on;
	}
}
