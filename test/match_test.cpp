// SPDX-License-Identifier: GPL-3.0-or-later
// Checks which tables the plugin hands to SPIKE 2: match_test.exe <table.vpx>...
#include "../src/Spike2LaunchPlugin.cpp"
#include <cstdio>

int wmain(int argc, wchar_t** argv)
{
   using namespace Spike2Launch;
   const std::string json = ReadFile(Spike2SetupJson());
   const auto pairings = ReadPairings(json);
   std::printf("%zu pairings; vpx_exe=%s\n", pairings.size(), StringField(json, "vpx_exe", 0, json.size()).value_or("?").c_str());
   for (int i = 1; i < argc; i++)
   {
      const auto p = FindPairing(fs::path(argv[i]), pairings);
      std::printf("%-12s %s\n", p ? p->title.c_str() : "-", Utf8(std::wstring(argv[i])).c_str());
   }
   return 0;
}
