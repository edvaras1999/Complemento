#include <SKSE.h>
#include <SKSE/PluginAPI.h>
#include <SKSE/DebugLog.h>
#include <SKSE/GameMenus.h>
#include <SKSE/Scaleform.h>
#include <Skyrim/Menus/MenuManager.h>
#include <Skyrim/Menus/UIManager.h>
#include <Skyrim/Menus/UIMessage.h>
#include <windows.h>
#include <string>
#include <vector>

#include <Skyrim/Menus/UIManager.h>
#include "Overlay.h"
#include "Widget.h"
#include "Settings.h"
#include "Perf.h"

namespace
{
	const char *kMenuName = "ESD Message Menu";
	const char *kSwfPath = "EatingSleepingDrinking\\ESDMessage";		// Data\Interface\EatingSleepingDrinking\ESDMessage.swf

	DWORD LifeMs()
	{
		float s = ESDSettings::GetFloat("fMessageSeconds", 4.5f);
		if (s < 1.0f) s = 1.0f;
		if (s > 30.0f) s = 30.0f;
		return (DWORD)(s * 1000.0f);
	}
	DWORD FadeStartMs() { DWORD l = LifeMs(); return l > 1200 ? l - 900 : l / 2; }	// ultimos ~0,9 s: desvanece
	const size_t kMaxLines = 4;

	struct Line
	{
		std::string	text;
		DWORD		start;
	};

	class MessageMenu;
	MessageMenu			*g_menu = nullptr;
	bool				g_registered = false;
	CRITICAL_SECTION	g_lock;
	bool				g_lockInit = false;
	std::vector<Line>	g_lines;

	std::string Escape(const std::string &s)
	{
		std::string r;
		for (size_t i = 0; i < s.size(); i++)
		{
			if (s[i] == '&') r += "&amp;";
			else if (s[i] == '<') r += "&lt;";
			else if (s[i] == '>') r += "&gt;";
			else r += s[i];
		}
		return r;
	}

	std::string Html(const std::vector<Line> &lines, const char *color)
	{
		std::string h = "<p align=\"center\"><font face=\"$EverywhereMediumFont\" size=\"24\" color=\"";
		h += color;
		h += "\">";
		for (size_t i = 0; i < lines.size(); i++)
		{
			if (i) h += "<br>";
			h += Escape(lines[i].text);
		}
		h += "</font></p>";
		return h;
	}

	void FrameCore(GFxMovieView *view, const std::string &px, std::string &m_lastHtml, int &m_lastAlpha, float &m_lastOffset, DWORD &m_nextOffsetCheck)
	{
	DWORD now = GetTickCount();
	// nada para mostrar nem para limpar: sai sem trabalho (o menu esta sempre aberto)
	EnterCriticalSection(&g_lock);
	bool none = g_lines.empty();
	LeaveCriticalSection(&g_lock);
	if (none && m_lastHtml.empty() && m_lastOffset != -99999.0f && (int)(now - m_nextOffsetCheck) < 0)
		return;
	Perf::Scope perfScope(Perf::kOverlay);
	std::vector<Line> lines;
	EnterCriticalSection(&g_lock);
	for (size_t i = 0; i < g_lines.size();)
	{
		if (now - g_lines[i].start > LifeMs()) g_lines.erase(g_lines.begin() + i);
		else i++;
	}
	lines = g_lines;
	LeaveCriticalSection(&g_lock);

	std::string html;
	int alpha = 100;
	if (!lines.empty())
	{
		DWORD age = now - lines.back().start;
		DWORD life = LifeMs(), fade = FadeStartMs();
		if (age > fade)
		{
			alpha = 100 - (int)((age - fade) * 100 / (life - fade));
			if (alpha < 0) alpha = 0;
		}
		html = Html(lines, "#FFFFFF");
	}

	// posicao vertical (configuravel): 298 e a posicao base do campo no SWF (area de 720 de altura)
	float offset = m_lastOffset;
	if (m_lastOffset == -99999.0f || (int)(now - m_nextOffsetCheck) >= 0)
	{
		offset = ESDSettings::GetFloat("fMessageOffsetY", 0.0f);
		m_nextOffsetCheck = now + 1000;
	}
	if (offset != m_lastOffset)
	{
		GFxValue y1, y2;
		y1.SetNumber(298.0 + offset);
		y2.SetNumber(300.0 + offset);
		view->SetVariable((px + "msg._y").c_str(), y1);
		view->SetVariable((px + "shadow._y").c_str(), y2);
		m_lastOffset = offset;
	}

	if (html != m_lastHtml)
	{
		std::string shadow = lines.empty() ? std::string() : Html(lines, "#000000");
		GFxValue v;
		v.SetString(html.c_str());
		view->SetVariable((px + "msg.htmlText").c_str(), v);
		GFxValue s;
		s.SetString(shadow.c_str());
		view->SetVariable((px + "shadow.htmlText").c_str(), s);
		m_lastHtml = html;
	}
	if (alpha != m_lastAlpha)
	{
		GFxValue a;
		a.SetNumber((double)alpha);
		view->SetVariable((px + "msg._alpha").c_str(), a);
		view->SetVariable((px + "shadow._alpha").c_str(), a);
		m_lastAlpha = alpha;
	}
	}


	// ---- mensagens dentro do HUD do jogo (iWidgetHost=0) ----
	bool HudHost() { return ESDSettings::GetFloat("iWidgetHost", 0.0f) == 0.0f; }

	Widget::HudClip g_hudClip = { "ESDMsgHolder", "msg._alpha", 31010, nullptr, 0, 0, false, false, false };
	std::string g_hLastHtml;
	int			g_hLastAlpha = -1;
	float		g_hLastOffset = -99999.0f;
	DWORD		g_hNextCheck = 0;
	volatile LONG g_pump = 0;
	DWORD		g_pumpUntil = 0;

	class HudTickTask : public UIDelegate
	{
	public:
		TES_FORMHEAP_REDEFINE_NEW();
		void Run() override
		{
			GFxMovieView *v = Widget::HudView();
			if (!v) return;
			static const char *const kPaths[3] = { "EatingSleepingDrinking/ESDMessage.swf", "Interface/EatingSleepingDrinking/ESDMessage.swf", "../EatingSleepingDrinking/ESDMessage.swf" };
			if (!Widget::HudEnsure(g_hudClip, kPaths, 3)) return;
			if (!g_hudClip.configured) { g_hLastHtml.clear(); g_hLastAlpha = -1; g_hLastOffset = -99999.0f; g_hNextCheck = 0; g_hudClip.configured = true; }
			FrameCore(v, "_root.ESDMsgHolder.", g_hLastHtml, g_hLastAlpha, g_hLastOffset, g_hNextCheck);
		}
		void Dispose() override { delete this; }
	};

	void QueueHudTick()
	{
		const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
		const SKSETaskInterface *task = plugin ? plugin->GetInterface(SKSETaskInterface::Version_2) : nullptr;
		if (task) task->AddUITask(new HudTickTask());
	}

	// fio leve: enquanto houver mensagens (ou a carregar o SWF) atualiza o texto e o desvanecer a cada 100 ms
	DWORD WINAPI PumpThread(LPVOID)
	{
		for (;;)
		{
			Sleep(100);
			QueueHudTick();
			EnterCriticalSection(&g_lock);
			bool idle = g_lines.empty();
			LeaveCriticalSection(&g_lock);
			if (idle && (int)(GetTickCount() - g_pumpUntil) >= 0) break;
		}
		InterlockedExchange(&g_pump, 0);
		return 0;
	}

	void StartPump(DWORD keepMs)
	{
		DWORD until = GetTickCount() + keepMs;
		if ((int)(until - g_pumpUntil) > 0) g_pumpUntil = until;
		if (InterlockedExchange(&g_pump, 1) == 0)
		{
			HANDLE h = CreateThread(NULL, 0, &PumpThread, NULL, 0, NULL);
			if (h) CloseHandle(h); else InterlockedExchange(&g_pump, 0);
		}
	}

	class MessageMenu : public IMenu
	{
		std::string	m_lastHtml;
		int			m_lastAlpha;
		float		m_lastOffset;
		DWORD		m_nextOffsetCheck;
	public:
		using GRefCountBaseStatImpl::operator new;
		using GRefCountBaseStatImpl::operator delete;

		MessageMenu() : m_lastAlpha(-1), m_lastOffset(-99999.0f), m_nextOffsetCheck(0)
		{
			if (LoadMovie(kSwfPath, GFxMovieView::SM_ShowAll, 0.0f))
			{
				menuDepth = 4;
				int mode = (int)ESDSettings::GetFloat("iMenuMode", 0.0f);
				if (mode == 1) flags = kType_DoNotDeleteOnClose;
				else if (mode == 2) flags = kType_DoNotDeleteOnClose | kType_DoNotPreventGameSave;
				else flags = kType_DoNotDeleteOnClose | kType_Unk0100 | kType_DoNotPreventGameSave;
				_MESSAGE("ESD: menu de mensagens carregado (Interface\\%s.swf)", kSwfPath);
			}
			else
				_MESSAGE("ERRO: nao consegui carregar Interface\\%s.swf", kSwfPath);
		}

		virtual ~MessageMenu()
		{
			if (g_menu == this) g_menu = nullptr;
		}

		virtual UInt32 ProcessMessage(UIMessage *message) override
		{
			if (message->type == UIMessage::kMessage_Open)
			{
				g_menu = this;
				_MESSAGE("ESD: menu de mensagens aberto");
			}
			else if (message->type == UIMessage::kMessage_Close)
			{
				if (g_menu == this) g_menu = nullptr;
			}
			return 2;
		}

		// chamado a cada frame: apaga linhas antigas, atualiza o texto e a transparencia
		virtual void NextFrame(UInt32 arg0, UInt32 arg1) override
		{
			IMenu::NextFrame(arg0, arg1);
			if (!g_lockInit || !view) return;

			FrameCore(view, "_root.", m_lastHtml, m_lastAlpha, m_lastOffset, m_nextOffsetCheck);
		}
	};
}

namespace Overlay
{
	void Register()
	{
		if (g_registered) return;
		if (ESDSettings::GetFloat("bPortOverlay", 1.0f) == 0.0f) { _MESSAGE("ESD: mensagens no centro desligadas (bPortOverlay=0)"); return; }
		if (!g_lockInit) { InitializeCriticalSection(&g_lock); g_lockInit = true; }
		if (HudHost())
		{
			g_registered = true;
			_MESSAGE("ESD: mensagens dentro do HUD do jogo (iWidgetHost=0); sem menu proprio");
			return;
		}
		MenuManager *mm = MenuManager::GetSingleton();
		if (!mm) return;
		mm->Register(kMenuName, []() -> IMenu * { return new MessageMenu(); });
		g_registered = true;
		_MESSAGE("ESD: menu de mensagens registado");
	}

	void Open()
	{
		if (!g_registered) return;
		if (HudHost()) { StartPump(12000); return; }		// carrega o SWF no HUD (ate ~12 s a tentar)
		if (g_menu) return;
		UIManager *ui = UIManager::GetSingleton();
		if (ui)
			ui->AddMessage(kMenuName, UIMessage::kMessage_Open, nullptr);
	}

	bool IsOpen()
	{
		return HudHost() ? g_hudClip.ready : (g_menu != nullptr);
	}

	void Push(const char *utf8Text)
	{
		if (!g_lockInit || !utf8Text || !*utf8Text) return;
		EnterCriticalSection(&g_lock);
		Line l;
		l.text = utf8Text;
		l.start = GetTickCount();
		g_lines.push_back(l);
		while (g_lines.size() > kMaxLines)
			g_lines.erase(g_lines.begin());
		LeaveCriticalSection(&g_lock);
		if (HudHost()) StartPump(1500);
	}
}
