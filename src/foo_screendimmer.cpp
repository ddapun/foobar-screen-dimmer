// foo_screendimmer - Screen Dimmer component for foobar2000
// While foobar2000 is running: keeps the monitor awake (no display power-off),
// and dims the screen after a configurable idle period. Restores on input.
// Settings: Preferences > Tools > Screen Dimmer.

#include <SDK/foobar2000.h>
#include <windows.h>
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <wbemidl.h>
#include <ole2.h>

#include <thread>
#include <atomic>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <algorithm>

#pragma comment(lib, "dxva2.lib")
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

DECLARE_COMPONENT_VERSION("Screen Dimmer", "1.0.0",
	"Keeps the monitor awake and dims the screen after idle while foobar2000 is open.\n"
	"Settings: Preferences > Tools > Screen Dimmer\n"
	"Uses DDC/CI for external monitors and WMI for internal laptop panels.");

VALIDATE_COMPONENT_FILENAME("foo_screendimmer.dll");

namespace {

const char* kCfgEnabled = "foo_screendimmer.enabled";
const char* kCfgSeconds = "foo_screendimmer.idleSeconds";
const char* kCfgPercent = "foo_screendimmer.dimPercent";
const int kDefaultSeconds = 120;
const int kDefaultPercent = 30;

bool cfgGetEnabled() {
	try { return fb2k::configStore::get()->getConfigBool(kCfgEnabled, true); } catch (...) { return true; }
}
int cfgGetSeconds() {
	long long v = kDefaultSeconds;
	try { v = fb2k::configStore::get()->getConfigInt(kCfgSeconds, kDefaultSeconds); } catch (...) {}
	if (v < 5) v = 5;
	if (v > 7200) v = 7200;
	return (int)v;
}
int cfgGetPercent() {
	long long v = kDefaultPercent;
	try { v = fb2k::configStore::get()->getConfigInt(kCfgPercent, kDefaultPercent); } catch (...) {}
	if (v < 5) v = 5;
	if (v > 100) v = 100;
	return (int)v;
}

std::string profileFile(const char* name) {
	const char* p = core_api::get_profile_path();
	if (p && _strnicmp(p, "file://", 7) == 0) p += 7;
	std::string d = p ? p : "";
	if (!d.empty() && d.back() != '\\' && d.back() != '/') d += '\\';
	return d + name;
}
std::string statePath() { return profileFile("foo_screendimmer.state"); }
std::string logPath() { return profileFile("foo_screendimmer.log"); }
void logEvent(const std::string& msg) {
	try {
		std::ofstream f(logPath().c_str(), std::ios::app | std::ios::binary);
		if (!f) return;
		SYSTEMTIME st; GetLocalTime(&st);
		char buf[64];
		sprintf_s(buf, "%04d-%02d-%02d %02d:%02d:%02d ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		f << buf << msg << "\r\n";
	} catch (...) {}
}

// ---------------------------------------------------------------- Win32 utils

DWORD getIdleMs() {
	LASTINPUTINFO lii = {};
	lii.cbSize = sizeof(lii);
	if (!GetLastInputInfo(&lii)) return 0;
	return GetTickCount() - lii.dwTime;
}

bool isFullscreenApp() {
	HWND h = GetForegroundWindow();
	if (!h || IsIconic(h)) return false;
	wchar_t cls[128] = {};
	GetClassNameW(h, cls, 127);
	if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) return false;
	RECT wr;
	if (!GetWindowRect(h, &wr)) return false;
	HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
	if (!mon) return false;
	MONITORINFO mi = {};
	mi.cbSize = sizeof(mi);
	if (!GetMonitorInfoW(mon, &mi)) return false;
	const RECT& mr = mi.rcMonitor;
	return wr.left <= mr.left + 2 && wr.top <= mr.top + 2 && wr.right >= mr.right - 2 && wr.bottom >= mr.bottom - 2;
}

// ---------------------------------------------------------------- DDC/CI (dxva2)

std::vector<PHYSICAL_MONITOR> enumPhysicalMonitors() {
	std::vector<PHYSICAL_MONITOR> out;
	EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
		auto* out = reinterpret_cast<std::vector<PHYSICAL_MONITOR>*>(lp);
		DWORD count = 0;
		if (GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) && count > 0) {
			std::vector<PHYSICAL_MONITOR> arr(count);
			if (GetPhysicalMonitorsFromHMONITOR(hMon, count, arr.data())) {
				for (auto& pm : arr) out->push_back(pm);
			}
		}
		return TRUE;
	}, reinterpret_cast<LPARAM>(&out));
	return out;
}

std::vector<int> ddcGetCurrent() {
	std::vector<int> res;
	auto pms = enumPhysicalMonitors();
	for (auto& pm : pms) {
		MC_VCP_CODE_TYPE vct = MC_MOMENTARY;
		DWORD cur = 0, max = 0;
		if (GetVCPFeatureAndVCPFeatureReply(pm.hPhysicalMonitor, 0x10, &vct, &cur, &max) && max > 0) res.push_back((int)cur);
		else res.push_back(-1);
	}
	if (!pms.empty()) DestroyPhysicalMonitors((DWORD)pms.size(), pms.data());
	return res;
}

void ddcSetValues(const std::vector<int>& vals) {
	auto pms = enumPhysicalMonitors();
	for (size_t i = 0; i < pms.size(); ++i) {
		if (i >= vals.size() || vals[i] < 0) continue;
		MC_VCP_CODE_TYPE vct = MC_MOMENTARY;
		DWORD cur = 0, max = 0;
		if (!GetVCPFeatureAndVCPFeatureReply(pms[i].hPhysicalMonitor, 0x10, &vct, &cur, &max) || max == 0) continue;
		DWORD v = (DWORD)vals[i];
		if (v > max) v = max;
		SetVCPFeature(pms[i].hPhysicalMonitor, 0x10, v);
	}
	if (!pms.empty()) DestroyPhysicalMonitors((DWORD)pms.size(), pms.data());
}

void ddcSetPercent(int percent) {
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	auto pms = enumPhysicalMonitors();
	for (auto& pm : pms) {
		MC_VCP_CODE_TYPE vct = MC_MOMENTARY;
		DWORD cur = 0, max = 0;
		if (!GetVCPFeatureAndVCPFeatureReply(pm.hPhysicalMonitor, 0x10, &vct, &cur, &max) || max == 0) continue;
		DWORD v = (DWORD)((unsigned long long)max * (unsigned)percent / 100);
		SetVCPFeature(pm.hPhysicalMonitor, 0x10, v);
	}
	if (!pms.empty()) DestroyPhysicalMonitors((DWORD)pms.size(), pms.data());
}

// ---------------------------------------------------------------- WMI (internal laptop panels)

bool wmiGetBrightness(std::vector<std::pair<std::wstring, int>>& out) {
	out.clear();
	IWbemLocator* loc = nullptr;
	if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&loc))) || !loc) return false;
	IWbemServices* svc = nullptr;
	BSTR ns = SysAllocString(L"ROOT\\WMI");
	HRESULT hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
	SysFreeString(ns);
	loc->Release();
	if (FAILED(hr) || !svc) return false;
	CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
	IEnumWbemClassObject* en = nullptr;
	BSTR lang = SysAllocString(L"WQL");
	BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightness");
	hr = svc->ExecQuery(lang, query, WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
	SysFreeString(lang);
	SysFreeString(query);
	if (SUCCEEDED(hr) && en) {
		for (;;) {
			IWbemClassObject* obj = nullptr;
			ULONG ret = 0;
			hr = en->Next(2000, 1, &obj, &ret);
			if (FAILED(hr) || !obj || ret == 0) break;
			VARIANT vName, vCur;
			VariantInit(&vName);
			VariantInit(&vCur);
			if (SUCCEEDED(obj->Get(L"InstanceName", 0, &vName, nullptr, nullptr)) && vName.vt == VT_BSTR &&
				SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &vCur, nullptr, nullptr))) {
				int cur = 0;
				switch (vCur.vt) {
				case VT_I1: cur = vCur.cVal; break;
				case VT_UI1: cur = vCur.bVal; break;
				case VT_I2: cur = vCur.iVal; break;
				case VT_UI2: cur = vCur.uiVal; break;
				case VT_I4: cur = vCur.lVal; break;
				case VT_UI4: cur = (int)vCur.ulVal; break;
				case VT_INT: cur = vCur.intVal; break;
				case VT_UINT: cur = (int)vCur.uintVal; break;
				case VT_BSTR: cur = _wtoi(vCur.bstrVal); break;
				default: cur = 0; break;
				}
				out.push_back({ std::wstring(vName.bstrVal), cur });
			}
			VariantClear(&vName);
			VariantClear(&vCur);
			obj->Release();
		}
		en->Release();
	}
	svc->Release();
	return !out.empty();
}

// if targets is empty -> set all monitors to setAllTo; else restore per-instance values from targets
void wmiSetBrightness(const std::vector<std::pair<std::wstring, int>>& targets, int setAllTo) {
	IWbemLocator* loc = nullptr;
	if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&loc))) || !loc) return;
	IWbemServices* svc = nullptr;
	BSTR ns = SysAllocString(L"ROOT\\WMI");
	HRESULT hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
	SysFreeString(ns);
	loc->Release();
	if (FAILED(hr) || !svc) return;
	CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

	// class object is needed for the method signature
	IWbemClassObject* cls = nullptr;
	BSTR clsPath = SysAllocString(L"WmiMonitorBrightnessMethods");
	HRESULT hrCls = svc->GetObject(clsPath, 0, nullptr, &cls, nullptr);
	SysFreeString(clsPath);
	if (FAILED(hrCls) || !cls) { svc->Release(); return; }

	IEnumWbemClassObject* en = nullptr;
	BSTR lang = SysAllocString(L"WQL");
	BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods");
	hr = svc->ExecQuery(lang, query, WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en);
	SysFreeString(lang);
	SysFreeString(query);
	if (SUCCEEDED(hr) && en) {
		for (;;) {
			IWbemClassObject* obj = nullptr;
			ULONG ret = 0;
			hr = en->Next(2000, 1, &obj, &ret);
			if (FAILED(hr) || !obj || ret == 0) break;
			VARIANT vName;
			VariantInit(&vName);
			if (SUCCEEDED(obj->Get(L"InstanceName", 0, &vName, nullptr, nullptr)) && vName.vt == VT_BSTR) {
				int level = -1;
				if (targets.empty()) {
					level = setAllTo;
				} else {
					std::wstring name(vName.bstrVal);
					for (auto& t : targets) if (t.first == name) { level = t.second; break; }
				}
				if (level >= 0) {
					if (level > 100) level = 100;
					VARIANT vPath;
					VariantInit(&vPath);
					if (SUCCEEDED(obj->Get(L"__PATH", 0, &vPath, nullptr, nullptr)) && vPath.vt == VT_BSTR) {
						IWbemClassObject* inParams = nullptr;
						if (SUCCEEDED(cls->GetMethod(L"WmiSetBrightness", 0, &inParams, nullptr)) && inParams) {
							VARIANT vT, vB;
							VariantInit(&vT);
							VariantInit(&vB);
							vT.vt = VT_I4; vT.lVal = 1;
							vB.vt = VT_UI1; vB.bVal = (BYTE)level;
							inParams->Put(L"Timeout", 0, &vT, 0);
							inParams->Put(L"Brightness", 0, &vB, 0);
							IWbemClassObject* outParams = nullptr;
							BSTR method = SysAllocString(L"WmiSetBrightness");
							svc->ExecMethod(vPath.bstrVal, method, 0, nullptr, inParams, &outParams, nullptr);
							SysFreeString(method);
							if (outParams) outParams->Release();
							inParams->Release();
						}
					}
					VariantClear(&vPath);
				}
			}
			VariantClear(&vName);
			obj->Release();
		}
		en->Release();
	}
	cls->Release();
	svc->Release();
}

// ---------------------------------------------------------------- state persistence

struct SavedState {
	std::vector<int> ddc;
	std::vector<std::pair<std::wstring, int>> wmi;
};

void saveState(const SavedState& s) {
	std::ofstream f(statePath().c_str(), std::ios::binary | std::ios::trunc);
	if (!f) return;
	if (!s.ddc.empty()) {
		f << "DDC";
		for (int v : s.ddc) f << " " << v;
		f << "\n";
	}
	for (auto& w : s.wmi) {
		int len = WideCharToMultiByte(CP_UTF8, 0, w.first.c_str(), (int)w.first.size(), nullptr, 0, nullptr, nullptr);
		std::string utf8(len > 0 ? len : 0, '\0');
		if (len > 0) WideCharToMultiByte(CP_UTF8, 0, w.first.c_str(), (int)w.first.size(), &utf8[0], len, nullptr, nullptr);
		f << "WMI " << utf8 << " " << w.second << "\n";
	}
}

bool loadState(SavedState& s) {
	s.ddc.clear();
	s.wmi.clear();
	std::ifstream f(statePath().c_str(), std::ios::binary);
	if (!f) return false;
	std::string line;
	bool any = false;
	while (std::getline(f, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.rfind("DDC", 0) == 0) {
			std::istringstream iss(line.substr(3));
			int v;
			while (iss >> v) s.ddc.push_back(v);
			any = true;
		} else if (line.rfind("WMI ", 0) == 0) {
			std::string rest = line.substr(4);
			size_t sp = rest.rfind(' ');
			if (sp != std::string::npos) {
				std::string nameUtf8 = rest.substr(0, sp);
				int val = atoi(rest.c_str() + sp + 1);
				int wlen = MultiByteToWideChar(CP_UTF8, 0, nameUtf8.c_str(), (int)nameUtf8.size(), nullptr, 0);
				std::wstring wname(wlen > 0 ? wlen : 0, L'\0');
				if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, nameUtf8.c_str(), (int)nameUtf8.size(), &wname[0], wlen);
				s.wmi.push_back({ wname, val });
				any = true;
			}
		}
	}
	return any;
}

// ---------------------------------------------------------------- worker thread

std::atomic<bool> g_stop{ false };
std::thread g_thread;
bool g_dimmed = false;
SavedState g_saved;

void doDim(int percent) {
	g_saved.ddc = ddcGetCurrent();
	wmiGetBrightness(g_saved.wmi);
	saveState(g_saved);
	ddcSetPercent(percent);
	wmiSetBrightness({}, percent);
	g_dimmed = true;
	logEvent("dim " + std::to_string(percent) + "%");
}

void doRestore() {
	if (!g_dimmed) return;
	ddcSetValues(g_saved.ddc);
	if (!g_saved.wmi.empty()) wmiSetBrightness(g_saved.wmi, 0);
	DeleteFileA(statePath().c_str());
	g_dimmed = false;
	logEvent("restore");
}

void workerProc() {
	HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	// recover stale state left by a previous crash while dimmed
	{
		SavedState stale;
		if (loadState(stale)) {
			if (!stale.ddc.empty()) ddcSetValues(stale.ddc);
			if (!stale.wmi.empty()) wmiSetBrightness(stale.wmi, 0);
			DeleteFileA(statePath().c_str());
			logEvent("recovered stale dim state");
		}
	}

	bool holdingDisplay = false;
	fb2k::objRef displayTask;
	bool dimmed = false;

	while (!g_stop.load()) {
		bool enabled = cfgGetEnabled();
		if (enabled) {
			if (!holdingDisplay) {
				try {
					displayTask = fb2k::powerManager::get()->makeTask("foo_screendimmer", fb2k::powerManager::flagDisplay);
					holdingDisplay = true;
					logEvent("enabled: keeping display awake");
				} catch (...) {}
			}
			int seconds = cfgGetSeconds();
			int percent = cfgGetPercent();
			DWORD idle = getIdleMs();
			bool full = isFullscreenApp();
			bool active = (idle < 1000) || full;
			if (!dimmed) {
				if (!active && idle >= (DWORD)seconds * 1000) {
					doDim(percent);
					dimmed = true;
				}
			} else if (active) {
				doRestore();
				dimmed = false;
			}
		} else {
			if (dimmed) { doRestore(); dimmed = false; }
			if (holdingDisplay) {
				displayTask.reset();
				holdingDisplay = false;
				logEvent("disabled: display keep-awake released");
			}
		}
		for (int i = 0; i < 5 && !g_stop.load(); ++i) Sleep(100);
	}

	if (dimmed) doRestore();
	if (holdingDisplay) { displayTask.reset(); holdingDisplay = false; }
	if (SUCCEEDED(hrCom)) CoUninitialize();
}

// ---------------------------------------------------------------- init / quit

class dimmerInitQuit : public initquit {
public:
	void on_init() override {
		g_stop = false;
		g_thread = std::thread(workerProc);
	}
	void on_quit() override {
		g_stop = true;
		if (g_thread.joinable()) g_thread.join();
	}
};
static initquit_factory_t<dimmerInitQuit> g_initquitFactory;

// ---------------------------------------------------------------- preferences page

#define IDC_ENABLE 1001
#define IDC_SECONDS 1002
#define IDC_SECONDS_LABEL 1003
#define IDC_PERCENT 1004
#define IDC_PERCENT_LABEL 1005

const wchar_t* kPageClass = L"FoobarScreenDimmerPrefsPage";

class dimmerPrefsInstance : public preferences_page_instance {
public:
	HWND m_hwnd = nullptr;
	preferences_page_callback::ptr m_cb;
	bool m_loading = false;
	bool m_snapEnabled = true;
	int m_snapSeconds = kDefaultSeconds;
	int m_snapPercent = kDefaultPercent;

	dimmerPrefsInstance(HWND parent, preferences_page_callback::ptr cb) : m_cb(cb) {
		ensureClassRegistered();
		m_hwnd = CreateWindowExW(0, kPageClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 480, 140, parent, nullptr, core_api::get_my_instance(), this);
		if (!m_hwnd) return;

		HFONT font = (HFONT)SendMessageW(parent, WM_GETFONT, 0, 0);
		if (!font) font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
		auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) -> HWND {
			HWND hc = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, m_hwnd, (HMENU)(INT_PTR)id, core_api::get_my_instance(), nullptr);
			if (hc && font) SendMessageW(hc, WM_SETFONT, (WPARAM)font, TRUE);
			return hc;
		};
		mk(L"BUTTON", L"Enable Screen Dimmer (keep display awake, dim when idle while foobar2000 is open)", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 14, 456, 22, IDC_ENABLE);
		mk(L"STATIC", L"Dim after idle (seconds):", SS_LEFT, 12, 52, 200, 20, IDC_SECONDS_LABEL);
		mk(L"EDIT", L"", ES_LEFT | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 270, 50, 80, 22, IDC_SECONDS);
		mk(L"STATIC", L"Brightness when dimmed (%):", SS_LEFT, 12, 86, 200, 20, IDC_PERCENT_LABEL);
		mk(L"EDIT", L"", ES_LEFT | ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 270, 84, 80, 22, IDC_PERCENT);

		loadFromConfig();
	}

	~dimmerPrefsInstance() {
		if (m_hwnd) { DestroyWindow(m_hwnd); m_hwnd = nullptr; }
	}

	t_uint32 get_state() override {
		t_uint32 st = preferences_state::resettable;
		if (hasChanged()) st |= preferences_state::changed;
		return st;
	}
	fb2k::hwnd_t get_wnd() override { return m_hwnd; }

	void apply() override {
		if (!m_hwnd) return;
		bool en = SendDlgItemMessageW(m_hwnd, IDC_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
		BOOL ok1 = FALSE, ok2 = FALSE;
		int sec = (int)GetDlgItemInt(m_hwnd, IDC_SECONDS, &ok1, FALSE);
		int pct = (int)GetDlgItemInt(m_hwnd, IDC_PERCENT, &ok2, FALSE);
		if (!ok1 || sec < 5) sec = 5;
		if (sec > 7200) sec = 7200;
		if (!ok2 || pct < 5) pct = 5;
		if (pct > 100) pct = 100;
		try {
			fb2k::configStore::get()->setConfigBool(kCfgEnabled, en);
			fb2k::configStore::get()->setConfigInt(kCfgSeconds, sec);
			fb2k::configStore::get()->setConfigInt(kCfgPercent, pct);
		} catch (...) {}
		loadFromConfig();
		m_cb->on_state_changed();
	}

	void reset() override {
		if (!m_hwnd) return;
		m_loading = true;
		SendDlgItemMessageW(m_hwnd, IDC_ENABLE, BM_SETCHECK, BST_CHECKED, 0);
		SetDlgItemInt(m_hwnd, IDC_SECONDS, kDefaultSeconds, FALSE);
		SetDlgItemInt(m_hwnd, IDC_PERCENT, kDefaultPercent, FALSE);
		m_loading = false;
		m_cb->on_state_changed();
	}

	void onUiChanged() {
		if (m_loading) return;
		if (m_cb.is_valid()) m_cb->on_state_changed();
	}

private:
	static void ensureClassRegistered() {
		static bool done = false;
		if (done) return;
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = &dimmerPrefsInstance::WndProc;
		wc.hInstance = core_api::get_my_instance();
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
		wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
		wc.lpszClassName = kPageClass;
		RegisterClassExW(&wc);
		done = true;
	}

	void loadFromConfig() {
		if (!m_hwnd) return;
		m_snapEnabled = cfgGetEnabled();
		m_snapSeconds = cfgGetSeconds();
		m_snapPercent = cfgGetPercent();
		m_loading = true;
		SendDlgItemMessageW(m_hwnd, IDC_ENABLE, BM_SETCHECK, m_snapEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
		SetDlgItemInt(m_hwnd, IDC_SECONDS, m_snapSeconds, FALSE);
		SetDlgItemInt(m_hwnd, IDC_PERCENT, m_snapPercent, FALSE);
		m_loading = false;
	}

	bool hasChanged() {
		if (!m_hwnd) return false;
		bool en = SendDlgItemMessageW(m_hwnd, IDC_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
		BOOL ok1 = FALSE, ok2 = FALSE;
		int sec = (int)GetDlgItemInt(m_hwnd, IDC_SECONDS, &ok1, FALSE);
		int pct = (int)GetDlgItemInt(m_hwnd, IDC_PERCENT, &ok2, FALSE);
		if (!ok1) sec = -1;
		if (!ok2) pct = -1;
		return en != m_snapEnabled || sec != m_snapSeconds || pct != m_snapPercent;
	}

	static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
		dimmerPrefsInstance* self = nullptr;
		if (msg == WM_NCCREATE) {
			auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
			self = reinterpret_cast<dimmerPrefsInstance*>(cs->lpCreateParams);
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
		} else {
			self = reinterpret_cast<dimmerPrefsInstance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		}
		if (self) {
			if (msg == WM_COMMAND) {
				UINT id = LOWORD(wp);
				UINT code = HIWORD(wp);
				if ((id == IDC_ENABLE && code == BN_CLICKED) ||
					((id == IDC_SECONDS || id == IDC_PERCENT) && code == EN_CHANGE)) {
					self->onUiChanged();
					return 0;
				}
			} else if (msg == WM_NCDESTROY) {
				self->m_hwnd = nullptr;
				SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			}
		}
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
};

class dimmerPrefsPage : public preferences_page_v3 {
public:
	const char* get_name() override { return "Screen Dimmer"; }
	GUID get_guid() override {
		return GUID{ 0x7b1c9e2a, 0x3f5d, 0x4b8e, { 0x9c, 0x2f, 0x6a, 0x1d, 0x8e, 0x4b, 0x5c, 0x11 } };
	}
	GUID get_parent_guid() override { return preferences_page::guid_tools; }
	preferences_page_instance::ptr instantiate(fb2k::hwnd_t parent, preferences_page_callback::ptr callback) override {
		preferences_page_instance::ptr inst = fb2k::service_new<dimmerPrefsInstance>((HWND)parent, callback);
		return inst;
	}
};
static preferences_page_factory_t<dimmerPrefsPage> g_prefsPageFactory;

} // namespace
