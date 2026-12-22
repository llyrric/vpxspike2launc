// SPDX-License-Identifier: GPL-3.0-or-later
// SPIKE 2 Launch: lets the VPX 10.9 front end start SPIKE 2 tables.
//
// A SPIKE 2 table cannot run inside the front end's own VPX: the SPIKE 2 VPX app
// (github ajbergh/spike2-vpx) has to boot the Stern emulator with the game's SD
// image first, then open the "(PAD)" table in the Legacy VPX build. So when a table
// paired in the SPIKE 2 app is started here, this plugin:
//   1. starts spike2-handoff.ps1 (next to this dll), which starts the game through the SPIKE 2
//      app's own launcher at once, reports its progress, and restarts VPX after the game;
//   2. presses Exit Game to go back to the front end, which shows a loading message (buttons
//      ignored) until SPIKE 2's VPX window is up, then closes.
//
// Which tables are SPIKE 2 tables comes from the SPIKE 2 app's pairings
// (%LOCALAPPDATA%\Spike2Vpx\setup.json, "games"): the paired (PAD) table, any other
// .vpx in its folder, and any hard link to one of those (same file elsewhere).
//
// Install only in the standalone VPX 10.9, never in the Legacy build SPIKE 2 uses.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "MsgPlugin.h"
#include "VPXPlugin.h"
#include "LoggingPlugin.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace std::string_literals;
namespace fs = std::filesystem;

namespace Spike2Launch {

static const MsgPluginAPI* msgApi = nullptr;
static VPXPluginAPI* vpxApi = nullptr;
static uint32_t endpointId = 0;
static unsigned int onGameStartId = 0;
static unsigned int onGameEndId = 0;
static unsigned int onPrepareFrameId = 0;
static unsigned int onActionChangedId = 0;

// Exit Game presses, driven from OnPrepareFrame (actions are only mapped after OnGameStart)
static int exitFrame = 0;

LPI_USE_CPP();
#define LOGI Spike2Launch::LPI_LOGI_CPP
#define LOGW Spike2Launch::LPI_LOGW_CPP
#define LOGE Spike2Launch::LPI_LOGE_CPP
LPI_IMPLEMENT_CPP

///////////////////////////////////////////////////////////////////////////////
// Helpers

static std::wstring Widen(const std::string& s, UINT codePage)
{
   if (s.empty())
      return {};
   const int n = MultiByteToWideChar(codePage, 0, s.data(), (int)s.size(), nullptr, 0);
   std::wstring w(n, L'\0');
   MultiByteToWideChar(codePage, 0, s.data(), (int)s.size(), w.data(), n);
   return w;
}

static std::string Utf8(const std::wstring& w)
{
   if (w.empty())
      return {};
   const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
   std::string s(n, '\0');
   WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
   return s;
}

static std::string Utf8(const fs::path& p) { return Utf8(p.wstring()); }

static bool SamePath(const fs::path& a, const fs::path& b)
{
   const std::wstring x = a.lexically_normal().wstring(), y = b.lexically_normal().wstring();
   return CompareStringOrdinal(x.c_str(), (int)x.size(), y.c_str(), (int)y.size(), TRUE) == CSTR_EQUAL;
}

static fs::path PluginFolder()
{
   HMODULE module = nullptr;
   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
      reinterpret_cast<LPCWSTR>(&PluginFolder), &module);
   wchar_t buf[MAX_PATH * 2] {};
   GetModuleFileNameW(module, buf, (DWORD)std::size(buf));
   return fs::path(buf).parent_path();
}

static fs::path ExePath()
{
   wchar_t buf[MAX_PATH * 2] {};
   GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
   return fs::path(buf);
}

static fs::path MarkerPath() { return PluginFolder() / "handoff.pending"; }

// Volume serial + file index: the same for every hard link of one file
static std::optional<std::pair<uint32_t, uint64_t>> FileId(const fs::path& p)
{
   HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
   if (h == INVALID_HANDLE_VALUE)
      return std::nullopt;
   BY_HANDLE_FILE_INFORMATION info {};
   const BOOL ok = GetFileInformationByHandle(h, &info);
   CloseHandle(h);
   if (!ok)
      return std::nullopt;
   return std::make_pair((uint32_t)info.dwVolumeSerialNumber, ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow);
}

///////////////////////////////////////////////////////////////////////////////
// SPIKE 2 VPX pairings (a minimal reader for the parts of setup.json used here)

struct Pairing
{
   std::string title; // SPIKE 2 game id, e.g. munsters_pro
   fs::path table;    // the (PAD) table
};

static std::string ReadFile(const fs::path& p)
{
   std::ifstream f(p, std::ios::binary);
   std::stringstream ss;
   ss << f.rdbuf();
   return ss.str();
}

// Decodes the JSON string starting at s[pos] == '"'; pos ends after the closing quote
static std::optional<std::string> JsonString(const std::string& s, size_t& pos)
{
   if (pos >= s.size() || s[pos] != '"')
      return std::nullopt;
   std::string out;
   for (pos++; pos < s.size(); pos++)
   {
      char c = s[pos];
      if (c == '"')
      {
         pos++;
         return out;
      }
      if (c != '\\')
      {
         out += c;
         continue;
      }
      if (++pos >= s.size())
         return std::nullopt;
      c = s[pos];
      switch (c)
      {
      case 'n': out += '\n'; break;
      case 't': out += '\t'; break;
      case 'r': out += '\r'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'u':
      {
         if (pos + 4 >= s.size())
            return std::nullopt;
         unsigned int cp = std::stoul(s.substr(pos + 1, 4), nullptr, 16);
         pos += 4;
         if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 < s.size() && s[pos + 1] == '\\' && s[pos + 2] == 'u')
         {
            const unsigned int lo = std::stoul(s.substr(pos + 3, 4), nullptr, 16);
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            pos += 6;
         }
         std::wstring w;
         if (cp >= 0x10000)
         {
            w += (wchar_t)(0xD800 + ((cp - 0x10000) >> 10));
            w += (wchar_t)(0xDC00 + ((cp - 0x10000) & 0x3FF));
         }
         else
            w += (wchar_t)cp;
         out += Utf8(w);
         break;
      }
      default: out += c; break; // \" \\ \/
      }
   }
   return std::nullopt;
}

// Value of "key": "..." at or after pos, before limit
static std::optional<std::string> StringField(const std::string& s, const std::string& key, size_t from, size_t limit)
{
   const std::string k = "\"" + key + "\"";
   size_t p = s.find(k, from);
   if (p == std::string::npos || p >= limit)
      return std::nullopt;
   p = s.find(':', p + k.size());
   if (p == std::string::npos)
      return std::nullopt;
   p = s.find_first_not_of(" \t\r\n", p + 1);
   if (p == std::string::npos)
      return std::nullopt;
   return JsonString(s, p);
}

static fs::path Spike2SetupJson()
{
   wchar_t buf[MAX_PATH] {};
   if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH) == 0)
      return {};
   return fs::path(buf) / "Spike2Vpx" / "setup.json";
}

// Reads the "games" array: each object's "title" and "table"
static std::vector<Pairing> ReadPairings(const std::string& json)
{
   std::vector<Pairing> pairings;
   size_t p = json.find("\"games\"");
   if (p == std::string::npos)
      return pairings;
   p = json.find('[', p);
   if (p == std::string::npos)
      return pairings;
   // Walk the array's top level objects
   int depth = 0;
   size_t objStart = std::string::npos;
   for (size_t i = p + 1; i < json.size(); i++)
   {
      const char c = json[i];
      if (c == '"')
      {
         size_t q = i;
         if (!JsonString(json, q))
            break;
         i = q - 1;
         continue;
      }
      if (c == '{' || c == '[')
      {
         if (depth++ == 0 && c == '{')
            objStart = i;
      }
      else if (c == '}' || c == ']')
      {
         if (depth == 0)
            break; // end of "games"
         if (--depth == 0 && c == '}' && objStart != std::string::npos)
         {
            const auto title = StringField(json, "title", objStart, i);
            const auto table = StringField(json, "table", objStart, i);
            if (title && table && !title->empty() && !table->empty())
               pairings.push_back({ *title, fs::path(Widen(*table, CP_UTF8)) });
            objStart = std::string::npos;
         }
      }
   }
   return pairings;
}

// The paired game for this table, if it is a SPIKE 2 table
static std::optional<Pairing> FindPairing(const fs::path& table, const std::vector<Pairing>& pairings)
{
   const auto tableId = FileId(table);
   for (const Pairing& pairing : pairings)
   {
      if (SamePath(table, pairing.table))
         return pairing;
      std::error_code ec;
      for (const auto& entry : fs::directory_iterator(pairing.table.parent_path(), ec))
      {
         if (!entry.is_regular_file(ec) || _wcsicmp(entry.path().extension().c_str(), L".vpx") != 0)
            continue;
         if (SamePath(table, entry.path()))
            return pairing;
         if (tableId && FileId(entry.path()) == tableId)
            return pairing;
      }
   }
   return std::nullopt;
}

///////////////////////////////////////////////////////////////////////////////
// Handoff

static std::wstring Base64(const std::string& data)
{
   static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
   std::wstring out;
   size_t i = 0;
   for (; i + 2 < data.size(); i += 3)
   {
      const uint32_t v = ((uint8_t)data[i] << 16) | ((uint8_t)data[i + 1] << 8) | (uint8_t)data[i + 2];
      out += chars[(v >> 18) & 63]; out += chars[(v >> 12) & 63]; out += chars[(v >> 6) & 63]; out += chars[v & 63];
   }
   if (i + 1 == data.size())
   {
      const uint32_t v = (uint8_t)data[i] << 16;
      out += chars[(v >> 18) & 63]; out += chars[(v >> 12) & 63]; out += L"==";
   }
   else if (i + 2 == data.size())
   {
      const uint32_t v = ((uint8_t)data[i] << 16) | ((uint8_t)data[i + 1] << 8);
      out += chars[(v >> 18) & 63]; out += chars[(v >> 12) & 63]; out += chars[(v >> 6) & 63]; out += L'=';
   }
   return out;
}

// The command line VPX was started with, without the program name
static std::wstring VpxArguments()
{
   const wchar_t* cmd = GetCommandLineW();
   bool quoted = false;
   while (*cmd && (quoted || (*cmd != L' ' && *cmd != L'\t')))
   {
      if (*cmd == L'"')
         quoted = !quoted;
      cmd++;
   }
   while (*cmd == L' ' || *cmd == L'\t')
      cmd++;
   return cmd;
}

// Starts spike2-handoff.ps1; returns its process id, 0 on failure
static DWORD StartHelper(const std::string& game, const fs::path& table)
{
   const fs::path script = PluginFolder() / "spike2-handoff.ps1";
   if (!fs::exists(script))
   {
      LOGE("Missing "s + Utf8(script));
      return 0;
   }
   wchar_t sysDir[MAX_PATH] {};
   GetSystemDirectoryW(sysDir, MAX_PATH);
   const fs::path powershell = fs::path(sysDir) / "WindowsPowerShell" / "v1.0" / "powershell.exe";
   // Strings that may hold quotes or non-ASCII characters go base64 (UTF-8)
   std::wstring cmd = L"\"" + powershell.wstring() + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \""
      + script.wstring() + L"\" -VpxPid " + std::to_wstring(GetCurrentProcessId())
      + L" -Game " + Base64(game)
      + L" -Table " + Base64(Utf8(table))
      + L" -VpxExe " + Base64(Utf8(ExePath()));
   // powershell -File drops an empty argument, so leave -VpxArgs out when there are none
   if (const std::wstring args = VpxArguments(); !args.empty())
      cmd += L" -VpxArgs " + Base64(Utf8(args));
   STARTUPINFOW si { sizeof(si) };
   si.dwFlags = STARTF_USESHOWWINDOW;
   si.wShowWindow = SW_HIDE;
   PROCESS_INFORMATION pi {};
   const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
   const std::wstring workDir = PluginFolder().wstring();
   std::wstring mutableCmd = cmd;
   BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, workDir.c_str(), &si, &pi);
   if (!ok)
   {
      mutableCmd = cmd;
      ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, flags, nullptr, workDir.c_str(), &si, &pi);
   }
   if (!ok)
   {
      LOGE("Could not start the SPIKE 2 handoff (error "s + std::to_string(GetLastError()) + ")");
      return 0;
   }
   CloseHandle(pi.hThread);
   CloseHandle(pi.hProcess);
   return pi.dwProcessId;
}

static bool ProcessAlive(DWORD pid)
{
   if (pid == 0)
      return false;
   HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
   if (h == nullptr)
      return false;
   const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
   CloseHandle(h);
   return alive;
}

// handoff.pending: VPX pid, helper pid, start time (ms since boot), name to show
struct Marker
{
   DWORD vpxPid = 0;
   DWORD helperPid = 0;
   uint64_t startTick = 0;
   std::string name;
};

static void WriteMarker(const Marker& m)
{
   std::ofstream f(MarkerPath(), std::ios::trunc | std::ios::binary);
   f << m.vpxPid << "\n" << m.helperPid << "\n" << m.startTick << "\n" << m.name << "\n";
}

static std::optional<Marker> ReadMarker()
{
   std::ifstream f(MarkerPath(), std::ios::binary);
   if (!f)
      return std::nullopt;
   Marker m;
   f >> m.vpxPid >> m.helperPid >> m.startTick;
   f.ignore(1);
   std::getline(f, m.name);
   if (!m.name.empty() && m.name.back() == '\r')
      m.name.pop_back();
   if (!f && m.vpxPid == 0)
      return std::nullopt;
   return m;
}

// handoff.status, written by the helper: "step|text", "ready|", "failed|text"
static std::pair<std::string, std::string> ReadStatus()
{
   std::ifstream f(PluginFolder() / "handoff.status", std::ios::binary);
   std::string line;
   if (!f || !std::getline(f, line))
      return {};
   if (line.size() >= 3 && (uint8_t)line[0] == 0xEF && (uint8_t)line[1] == 0xBB && (uint8_t)line[2] == 0xBF)
      line.erase(0, 3);
   while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
      line.pop_back();
   const size_t bar = line.find('|');
   if (bar == std::string::npos)
      return { line, "" };
   return { line.substr(0, bar), line.substr(bar + 1) };
}

///////////////////////////////////////////////////////////////////////////////
// Events
//
// Table session of a SPIKE 2 table: start the helper (SPIKE 2 starts loading at once) and stay on
// the table, which shows its playfield and backglass as the loading screen, with a loading message
// and the buttons ignored. Once the helper reports SPIKE 2's VPX window, close VPX directly
// (QuitPlayer 3 = close the application: going back to the front end first would tear down and
// recreate the windows, showing the desktop). If SPIKE 2 fails, go back to the front end.

enum class Mode { None, ExitTable, Loading, Closing };
static Mode mode = Mode::None;
static Marker loading;
static unsigned int notification = 0;
static uint64_t lastPoll = 0;
static uint64_t closingSince = 0;
static bool tableSession = false;

static void Notify(const std::string& msg, int lengthMs)
{
   notification = notification ? vpxApi->UpdateNotification(notification, msg.c_str(), lengthMs) : vpxApi->PushNotification(msg.c_str(), lengthMs);
}

static void MSGPIAPI OnGameStart(const unsigned int, void*, void*)
{
   exitFrame = 0;
   notification = 0;
   mode = Mode::None;
   VPXTableInfo info {};
   vpxApi->GetTableInfo(&info);
   tableSession = info.path != nullptr && info.path[0] != '\0';
   if (!tableSession)
   {
      // Front end session: is a SPIKE 2 game loading for it?
      if (const auto m = ReadMarker(); m && m->vpxPid == GetCurrentProcessId())
      {
         if (ProcessAlive(m->helperPid))
         {
            loading = *m;
            mode = Mode::Loading;
            lastPoll = 0;
            LOGI("Front end: waiting for SPIKE 2 to load '"s + m->name + "'");
         }
         else
         {
            std::error_code ec;
            fs::remove(MarkerPath(), ec);
         }
      }
      return;
   }
   const fs::path table(Widen(info.path, CP_ACP)); // native narrow path

   const fs::path setupJson = Spike2SetupJson();
   std::error_code ec;
   if (setupJson.empty() || !fs::exists(setupJson, ec))
      return;
   const std::string json = ReadFile(setupJson);

   // Never hand off from the VPX that SPIKE 2 itself runs
   if (const auto vpxExe = StringField(json, "vpx_exe", 0, json.size()); vpxExe && SamePath(ExePath(), fs::path(Widen(*vpxExe, CP_UTF8))))
   {
      LOGI("This is the VPX the SPIKE 2 app uses: no handoff");
      return;
   }

   const auto pairing = FindPairing(table, ReadPairings(json));
   if (!pairing)
      return;

   LOGI("'"s + Utf8(table) + "' is SPIKE 2 game '" + pairing->title + "' (" + Utf8(pairing->table) + "): handing it to SPIKE 2 VPX");
   fs::remove(PluginFolder() / "handoff.status", ec);
   Marker m;
   m.vpxPid = GetCurrentProcessId();
   m.startTick = GetTickCount64();
   m.name = Utf8(pairing->table.parent_path().filename()); // the table folder, e.g. "Deadpool (Stern 2018)"
   m.helperPid = StartHelper(pairing->title, table);
   if (m.helperPid == 0)
   {
      Notify("SPIKE 2 Launch: could not start the SPIKE 2 handoff, see vpinball.log", 8000);
      return;
   }
   WriteMarker(m);
   loading = m;
   lastPoll = 0;
   mode = Mode::Loading;
   Notify("Loading " + m.name + " in SPIKE 2 VPX...", 3000);
}

static void MSGPIAPI OnGameEnd(const unsigned int, void*, void*)
{
   exitFrame = 0;
   notification = 0;
}

static void PressExit(bool pressed)
{
   VPXInputState state {};
   state.actionMask = 1ULL << VPXACTION_ExitGame;
   state.actionState = pressed ? state.actionMask : 0;
   vpxApi->SetInputState(&state);
}

static void PulseExit()
{
   // Press for a few frames, release, repeat (a press may first close a front end menu)
   const int phase = exitFrame++ % 45;
   if (phase == 10)
      PressExit(true);
   else if (phase == 14)
      PressExit(false);
}

static void PollLoading()
{
   const uint64_t now = GetTickCount64();
   if (now - lastPoll < 500)
      return;
   lastPoll = now;
   const int seconds = (int)((now - loading.startTick) / 1000);
   const auto [state, text] = ReadStatus();
   if (state == "ready")
   {
      LOGI("SPIKE 2 is up: closing VPX");
      Notify("Starting " + loading.name + "...", 5000);
      vpxApi->RunScript("QuitPlayer 3"); // CS_CLOSE_APP
      mode = Mode::Closing;
      closingSince = now;
      exitFrame = 0;
      return;
   }
   if (state == "failed" || !ProcessAlive(loading.helperPid))
   {
      const std::string why = state == "failed" ? text : "the handoff stopped"s;
      LOGE("SPIKE 2 could not start '"s + loading.name + "': " + why);
      Notify("SPIKE 2 could not start " + loading.name + ": " + why, 12000);
      std::error_code ec;
      fs::remove(MarkerPath(), ec);
      mode = tableSession ? Mode::ExitTable : Mode::None; // back to the front end
      exitFrame = 0;
      return;
   }
   std::string msg = "Loading " + loading.name + " in SPIKE 2 VPX";
   if (!text.empty())
      msg += " - " + text;
   msg += " (" + std::to_string(seconds) + " s)";
   Notify(msg, 2000);
}

static void MSGPIAPI OnPrepareFrame(const unsigned int, void*, void*)
{
   switch (mode)
   {
   case Mode::ExitTable:
      PulseExit();
      break;
   case Mode::Closing:
      // QuitPlayer closes VPX at once; if it did not, Exit (the handoff script forces it after 8 s)
      if (GetTickCount64() - closingSince > 3000)
         PulseExit();
      break;
   case Mode::Loading:
      PollLoading();
      break;
   default: break;
   }
}

// While loading, the table ignores the cabinet buttons (Exit included: SPIKE 2 is already starting)
static void MSGPIAPI OnActionChanged(const unsigned int, void*, void* msgData)
{
   if (mode == Mode::Loading && msgData != nullptr)
      static_cast<VPXActionEvent*>(msgData)->enableVPXProcessing = 0;
}

} // namespace Spike2Launch

using namespace Spike2Launch;

MSGPI_EXPORT void MSGPIAPI Spike2LaunchPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   msgApi = api;
   endpointId = sessionId;
   LPISetup(endpointId, msgApi);

   const unsigned int getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getVpxApiId, &vpxApi);
   msgApi->ReleaseMsgID(getVpxApiId);

   msgApi->SubscribeMsg(endpointId, onGameStartId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START), OnGameStart, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameEndId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END), OnGameEnd, nullptr);
   msgApi->SubscribeMsg(endpointId, onPrepareFrameId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_PREPARE_FRAME), OnPrepareFrame, nullptr);
   msgApi->SubscribeMsg(endpointId, onActionChangedId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_ACTION_CHANGED), OnActionChanged, nullptr);
}

MSGPI_EXPORT void MSGPIAPI Spike2LaunchPluginUnload()
{
   msgApi->UnsubscribeMsg(onGameStartId, OnGameStart, nullptr);
   msgApi->UnsubscribeMsg(onGameEndId, OnGameEnd, nullptr);
   msgApi->UnsubscribeMsg(onPrepareFrameId, OnPrepareFrame, nullptr);
   msgApi->UnsubscribeMsg(onActionChangedId, OnActionChanged, nullptr);
   msgApi->ReleaseMsgID(onGameStartId);
   msgApi->ReleaseMsgID(onGameEndId);
   msgApi->ReleaseMsgID(onPrepareFrameId);
   msgApi->ReleaseMsgID(onActionChangedId);
   msgApi->FlushPendingCallbacks(endpointId);
   msgApi = nullptr;
   vpxApi = nullptr;
}
