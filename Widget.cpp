#include <SKSE.h>
#include <SKSE/PluginAPI.h>
#include <SKSE/DebugLog.h>
#include <SKSE/GameMenus.h>
#include <SKSE/GameEvents.h>
#include <SKSE/Scaleform.h>
#include <Skyrim/Menus/MenuManager.h>
#include <Skyrim/Menus/UIManager.h>
#include <Skyrim/Menus/UIMessage.h>
#include <Skyrim/Events/MenuEvent.h>
#include <cmath>
#include <string>
#include <windows.h>

#include "Widget.h"
#include "Needs.h"
#include "Perf.h"
#include "Settings.h"
#include "Overlay.h"

namespace
{
	// 0 = widget principal (fome, sede, sono) ; 1 = widget opcional (corpo)
	struct WidgetCfg
	{
		const char *menuName;
		const char *swf;
		const char *enableKey;
		const char *alphaKey;
		const char *scaleKey;
		const char *posXKey;
		const char *posYKey;
		float		defX, defY;
	};

	const WidgetCfg kCfg[2] =
	{
		{ "ESD Widget Menu",    "EatingSleepingDrinking\\KNNWidgetMeter",          "bIsEnableWidgetPrimary",   "fPrimaryAlpha",   "fPrimaryScale",   "fPrimaryPosX",   "fPrimaryPosY",   -650.0f, 330.0f },
		{ "ESD Widget Op Menu", "EatingSleepingDrinking\\KNNWidgetMeter_Optional", "bIsEnableWidgetSecondary", "fSecondaryAlpha", "fSecondaryScale", "fSecondaryPosX", "fSecondaryPosY", -650.0f, 390.0f }
	};

	class IWidgetMenu;
	IWidgetMenu	*g_menu[2] = { nullptr, nullptr };
	bool		g_registered = false;
	bool		g_userHidden = false;				// escondido pelo jogador (tecla)
	DWORD		g_lastReopen = 0;
	int			g_reopens[2] = { 0, 0 };				// quantas vezes a vigia reabriu cada widget
	int			g_last[4] = { 9999, 9999, 9999, 9999 };		// ultimos valores enviados: fome, sede, sono, corpo

	// 0 = o widget e carregado DENTRO do HUD do jogo (como fazem os widgets do SkyUI); 1 = menu proprio (antigo)
	int Host() { return (int)ESDSettings::GetFloat("iWidgetHost", 0.0f); }

	Widget::HudClip g_clip[2] =
	{
		{ "ESDWidgetHolder0", "widget._x", 31000, nullptr, 0, 0, false, false, false },
		{ "ESDWidgetHolder1", "widget._x", 31001, nullptr, 0, 0, false, false, false }
	};

	// caminho completo de uma funcao/variavel do widget
	std::string P(int id, const char *fn)
	{
		std::string s = (Host() == 0) ? (std::string("_root.") + g_clip[id].holder + ".widget.") : std::string("_root.widget.");
		return s + fn;
	}

	bool Enabled(int id)
	{
		return ESDSettings::GetFloat(kCfg[id].enableKey, 0.0f) != 0.0f;
	}

	// (percentagem 1..100, lado positivo/negativo) como no original
	void Compute(float v, float threshold, float upperScale, float lowDenominator, int &mag, bool &positive)
	{
		float pct;
		if (v > threshold)
		{
			pct = floorf((v - threshold) / upperScale * 100.0f);
			positive = true;
		}
		else if (ceilf(v) == ceilf(threshold))
		{
			pct = 1.0f;
			positive = true;
		}
		else
		{
			pct = ceilf((v - threshold) / lowDenominator * 100.0f);
			positive = false;
		}
		int m = (int)fabsf(pct);
		if (m < 1) m = 1;
		if (m > 100) m = 100;
		mag = m;
	}

	void SendMeter(GFxMovieView *view, const char *fn, int slot, int mag, bool positive, bool force)
	{
		int signedValue = positive ? mag : -mag;
		if (!force && g_last[slot] == signedValue)
			return;
		GFxValue args[2];
		args[0].SetNumber((double)mag);
		args[1].SetNumber(positive ? 1.0 : 0.0);
		if (view->Invoke(fn, nullptr, args, 2))
			g_last[slot] = signedValue;
		else
			_MESSAGE("ESD: falhou ao chamar %s no widget", fn);
	}

	// setBodyHealthValue(percentagem): so um argumento
	void SendBody(GFxMovieView *view, const char *fn, int mag, bool force)
	{
		if (!force && g_last[3] == mag)
			return;
		GFxValue arg;
		arg.SetNumber((double)mag);
		if (view->Invoke(fn, nullptr, &arg, 1))
			g_last[3] = mag;
		else
			_MESSAGE("ESD: falhou ao chamar setBodyHealthValue no widget opcional");
	}

	void InvokeNumber(GFxMovieView *view, const char *fn, double v)
	{
		GFxValue arg;
		arg.SetNumber(v);
		if (!view->Invoke(fn, nullptr, &arg, 1))
			_MESSAGE("ESD: falhou ao chamar %s no widget", fn);
	}

	void ApplyValues(GFxMovieView *view, int id, bool force)
	{
		ESDSettings::Core s = ESDSettings::GetCore();
		float dayToDie = ESDSettings::GetFloat("fDayToDie", 0.0f);
		int mag;
		bool pos;

		if (id == 0)
		{
			if (s.hungry)
			{
				Compute(Needs::Get(Needs::kHungry), 1440.0f, 1440.0f, (dayToDie > 0.0f) ? 4320.0f * dayToDie : 1440.0f, mag, pos);
				SendMeter(view, P(id, "setHungryValue").c_str(), 0, mag, pos, force);
			}
			if (s.thirsty)
			{
				Compute(Needs::Get(Needs::kThirsty), 1440.0f, 1440.0f, (dayToDie > 0.0f) ? 4320.0f * dayToDie : 1440.0f, mag, pos);
				SendMeter(view, P(id, "setThirstyValue").c_str(), 1, mag, pos, force);
			}
			if (s.sleepiness)
			{
				Compute(Needs::Get(Needs::kSleepy), 720.0f, 2160.0f, (dayToDie > 0.0f) ? 1440.0f * dayToDie : 1440.0f, mag, pos);
				SendMeter(view, P(id, "setSleepinessValue").c_str(), 2, mag, pos, force);
			}
		}
		else if (s.bodyHealth)
		{
			// corpo: percentagem = valor / (intervalo * 1440) * 100, entre 1 e 100 (1 se o valor for <= 0)
			float v = Needs::Get(Needs::kBody);
			float denom = s.washBodyInterval * 1440.0f;
			float pct = (v <= 0.0f || denom <= 0.0f) ? 1.0f : floorf(v / denom * 100.0f);
			int m = (int)fabsf(pct);
			if (m < 1) m = 1;
			if (m > 100) m = 100;
			SendBody(view, P(id, "setBodyHealthValue").c_str(), m, force);
		}
	}

	double StageSize(GFxMovieView *view, const char *path, double fallback)
	{
		GFxValue v;
		if (view->GetVariable(&v, path) && v.IsNumber() && v.GetNumber() > 1.0)
			return v.GetNumber();
		return fallback;
	}

	// Garante o estado de visibilidade: visivel se ativado e nenhum menu que pause o jogo estiver aberto.
	void UpdateVisibility(GFxMovieView *view, int id)
	{
		if (Host() == 0)
		{
			// dentro do HUD: so se esconde o nosso clip (o HUD inteiro ja some nos menus)
			GFxValue vis;
			vis.SetBoolean(Enabled(id) && !g_userHidden);
			view->SetVariable((std::string("_root.") + g_clip[id].holder + "._visible").c_str(), vis);
			return;
		}
		MenuManager *mm = MenuManager::GetSingleton();
		bool pauseOpen = mm && mm->numPauseGame != 0;
		bool show = Enabled(id) && !pauseOpen && !g_userHidden;
		if (view->GetVisible() != show)
			view->SetVisible(show);
	}

	void ApplyConfig(GFxMovieView *view, int id)
	{
		const WidgetCfg &c = kCfg[id];
		bool enabled = Enabled(id);

		GFxValue flag;
		flag.SetBoolean(enabled);
		bool okInit = view->Invoke(P(id, "initNumbers").c_str(), nullptr, &flag, 1);

		InvokeNumber(view, P(id, "setAlpha").c_str(), ESDSettings::GetFloat(c.alphaKey, 90.0f));
		InvokeNumber(view, P(id, "setScale").c_str(), ESDSettings::GetFloat(c.scaleKey, 80.0f));

		// As posicoes das definicoes sao relativas ao centro de uma area de 1280x720; converte-se para o palco do SWF
		// e limita-se a ficar dentro dele.
		double sw = StageSize(view, "Stage.width", 550.0);
		double sh = StageSize(view, "Stage.height", 400.0);
		double x = sw * 0.5 + ESDSettings::GetFloat(c.posXKey, c.defX) * sw / 1280.0;
		double y = sh * 0.5 + ESDSettings::GetFloat(c.posYKey, c.defY) * sh / 720.0;
		if (x < 20.0) x = 20.0;
		if (x > sw - 20.0) x = sw - 20.0;
		if (y < 20.0) y = 20.0;
		if (y > sh - 20.0) y = sh - 20.0;

		GFxValue pos[2];
		pos[0].SetNumber(x);
		pos[1].SetNumber(y);
		bool okPos = view->Invoke(P(id, "setPosition").c_str(), nullptr, pos, 2);

		GFxValue gx, gy, gv;
		gx.SetNumber(x);
		gy.SetNumber(y);
		gv.SetBoolean(true);
		view->SetVariable(P(id, "_x").c_str(), gx);
		view->SetVariable(P(id, "_y").c_str(), gy);
		view->SetVariable(P(id, "_visible").c_str(), gv);

		UpdateVisibility(view, id);
		ApplyValues(view, id, true);

		_MESSAGE("ESD: widget %d configurado (ativado=%d, palco %gx%g, posicao %g,%g, initNumbers=%d, setPosition=%d, visivel=%d)",
			id, enabled ? 1 : 0, sw, sh, x, y, okInit ? 1 : 0, okPos ? 1 : 0, (Host() == 0) ? 1 : (view->GetVisible() ? 1 : 0));
	}

	//-----------------------------------------------------------
	// menus
	//-----------------------------------------------------------
	class IWidgetMenu : public IMenu
	{
	public:
		using GRefCountBaseStatImpl::operator new;
		using GRefCountBaseStatImpl::operator delete;
		int m_id;

		IWidgetMenu(int id) : m_id(id)
		{
			if (LoadMovie(kCfg[id].swf, GFxMovieView::SM_ShowAll, 0.0f))
			{
				menuDepth = (UInt8)(2 + id);
				int mode = (int)ESDSettings::GetFloat("iMenuMode", 0.0f);		// teste: 0 = como antes; 1 = so DoNotDeleteOnClose; 2 = DoNotDeleteOnClose + DoNotPreventGameSave
				if (mode == 1) flags = kType_DoNotDeleteOnClose;
				else if (mode == 2) flags = kType_DoNotDeleteOnClose | kType_DoNotPreventGameSave;
				else flags = kType_DoNotDeleteOnClose | kType_Unk0100 | kType_DoNotPreventGameSave;
				_MESSAGE("ESD: widget %d carregado (iMenuMode=%d)", id, mode);
				_MESSAGE("ESD: widget %d carregado (Interface\\%s.swf)", id, kCfg[id].swf);
			}
			else
				_MESSAGE("ERRO: nao consegui carregar Interface\\%s.swf", kCfg[id].swf);
		}

		virtual ~IWidgetMenu()
		{
			if (g_menu[m_id] == this) g_menu[m_id] = nullptr;
		}

		virtual UInt32 ProcessMessage(UIMessage *message) override
		{
			if (message->type == UIMessage::kMessage_Open)
			{
				g_menu[m_id] = this;
				Widget::QueueConfigure();
			}
			else if (message->type == UIMessage::kMessage_Close)
			{
				_MESSAGE("ESD: o jogo fechou o widget %d", m_id);
				if (g_menu[m_id] == this) g_menu[m_id] = nullptr;
			}
			return 2;
		}
	};

	class WidgetUITask : public UIDelegate
	{
		bool m_configure;
	public:
		WidgetUITask(bool configure) : m_configure(configure) {}

		TES_FORMHEAP_REDEFINE_NEW();

		void Run() override
		{
			Perf::Scope perfScope(Perf::kWidgetUI);
			if (Host() == 0)
			{
				GFxMovieView *hud = Widget::HudView();
				if (!hud) return;
				static const char *const kPaths[3] = { "EatingSleepingDrinking/KNNWidgetMeter.swf", "Interface/EatingSleepingDrinking/KNNWidgetMeter.swf", "../EatingSleepingDrinking/KNNWidgetMeter.swf" };
				static const char *const kPathsOp[3] = { "EatingSleepingDrinking/KNNWidgetMeter_Optional.swf", "Interface/EatingSleepingDrinking/KNNWidgetMeter_Optional.swf", "../EatingSleepingDrinking/KNNWidgetMeter_Optional.swf" };
				for (int id = 0; id < 2; id++)
				{
					if (!Enabled(id))
					{
						if (g_clip[id].ready) UpdateVisibility(hud, id);
						continue;
					}
					if (!Widget::HudEnsure(g_clip[id], id ? kPathsOp : kPaths, 3)) continue;
					if (m_configure || !g_clip[id].configured) { ApplyConfig(hud, id); g_clip[id].configured = true; }
					else { ApplyValues(hud, id, false); UpdateVisibility(hud, id); }
				}
				return;
			}
			for (int id = 0; id < 2; id++)
			{
				if (!g_menu[id]) continue;
				GFxMovieView *view = g_menu[id]->GetMovieView();
				if (!view) continue;
				if (m_configure) ApplyConfig(view, id);
				else
				{
					ApplyValues(view, id, false);
					UpdateVisibility(view, id);		// vigia: nunca fica escondido por engano
				}
			}
		}

		void Dispose() override { delete this; }
	};

	void QueueTask(bool configure)
	{
		const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
		const SKSETaskInterface *task = plugin ? plugin->GetInterface(SKSETaskInterface::Version_2) : nullptr;
		if (task)
			task->AddUITask(new WidgetUITask(configure));
	}

	// esconde os widgets enquanto houver menus que pausam o jogo (diario, inventario...), mostra-os ao fechar
	class WidgetMenuSink : public BSTEventSink<MenuOpenCloseEvent>
	{
	public:
		EventResult ReceiveEvent(MenuOpenCloseEvent *evn, BSTEventSource<MenuOpenCloseEvent> *src) override
		{
			if (!evn) return kEvent_Continue;
			MenuManager *mm = MenuManager::GetSingleton();
			if (!mm) return kEvent_Continue;

			for (int id = 0; id < 2; id++)
			{
				if (!g_menu[id]) continue;
				GFxMovieView *view = g_menu[id]->GetMovieView();
				if (!view) continue;

				if (evn->opening)
				{
					IMenu *menu = mm->GetMenu(evn->menuName);
					if (menu && (menu->flags & IMenu::kType_PauseGame) != 0)
						view->SetVisible(false);
				}
				else if (mm->numPauseGame == 0 && Enabled(id) && !g_userHidden)
					view->SetVisible(true);
			}
			return kEvent_Continue;
		}
	};

	WidgetMenuSink g_sink;
}

namespace Widget
{
	void Register()
	{
		if (g_registered) return;
		MenuManager *mm = MenuManager::GetSingleton();
		if (!mm) return;
		if (Host() != 0)
		{
			mm->Register(kCfg[0].menuName, []() -> IMenu * { return new IWidgetMenu(0); });
			mm->Register(kCfg[1].menuName, []() -> IMenu * { return new IWidgetMenu(1); });
		}
		else _MESSAGE("ESD: widgets dentro do HUD do jogo (iWidgetHost=0); sem menus proprios");
		mm->GetMenuOpenCloseEventSource()->AddEventSink(&g_sink);
		g_registered = true;
		g_userHidden = ESDSettings::GetFloat("bWidgetUserHidden", 0.0f) != 0.0f;
		_MESSAGE("ESD: menus dos widgets registados");
	}

	void Open()
	{
		if (!g_registered) return;
		if (Host() == 0) { QueueTask(true); return; }
		UIManager *ui = UIManager::GetSingleton();
		if (!ui) return;
		for (int id = 0; id < 2; id++)
			if (!g_menu[id] && Enabled(id))
				ui->AddMessage(kCfg[id].menuName, UIMessage::kMessage_Open, nullptr);
	}

	void QueueConfigure()
	{
		bool anyOpen = (Host() == 0) || g_menu[0] || g_menu[1];
		if (anyOpen) QueueTask(true);
		Open();			// abre o que esteja ativado e ainda fechado (ao abrir, configura-se sozinho)
	}

	void QueueUpdate()
	{
		if (Host() == 0 || g_menu[0] || g_menu[1]) QueueTask(false);
	}

	// Se o jogo fechar um widget ativado (por exemplo em combate ou numa cena), volta a abri-lo.
	void Watchdog()
	{
		if (!g_registered || !Needs::IsReady()) return;		// nunca no menu principal nem durante o carregamento
		if (Host() == 0) { QueueTask(false); return; }
		DWORD now = GetTickCount();
		if (g_lastReopen != 0 && now - g_lastReopen < 8000) return;
		for (int id = 0; id < 2; id++)
		{
			if (!g_menu[id] && Enabled(id) && g_reopens[id] < 6)
			{
				g_reopens[id]++;
				g_lastReopen = now;
				_MESSAGE("ESD: widget %d estava fechado: a reabrir", id);
				Open();
				return;
			}
		}
	}

	void ToggleUserHidden()
	{
		g_userHidden = !g_userHidden;
		ESDSettings::SetFloat("bWidgetUserHidden", g_userHidden ? 1.0f : 0.0f);
		ESDSettings::Save();
		Overlay::Push(g_userHidden ? "ESD HUD: hidden" : "ESD HUD: shown");
		QueueTask(false);			// aplica a visibilidade ja
	}

	// vista do HUD Menu do jogo (nullptr se nao existir)
	GFxMovieView *HudView()
	{
		MenuManager *mm = MenuManager::GetSingleton();
		if (!mm) return nullptr;
		BSFixedString hudName("HUD Menu");
		IMenu *hud = mm->GetMenu(hudName);
		return hud ? hud->GetMovieView() : nullptr;
	}

	// Garante que o SWF esta carregado dentro do HUD (createEmptyMovieClip + loadMovie), como fazem os widgets do SkyUI.
	// Tenta varios caminhos (o Scaleform resolve os relativos de forma diferente). Devolve true quando o clip ja existe.
	bool HudEnsure(HudClip &c, const char *const *paths, int npaths)
	{
		GFxMovieView *v = HudView();
		if (!v) { c.view = nullptr; c.ready = false; return false; }
		if ((void *)v != c.view) { c.view = (void *)v; c.ready = false; c.configured = false; c.attempt = 0; c.lastTry = 0; c.failedLogged = false; }

		std::string probe = std::string("_root.") + c.holder + "." + c.probe;
		GFxValue t;
		bool there = v->GetVariable(&t, probe.c_str()) && t.IsNumber();
		if (there)
		{
			if (!c.ready) _MESSAGE("ESD: %s carregado no HUD (tentativa %d)", c.holder, c.attempt);
			c.ready = true;
			return true;
		}
		if (c.ready) { c.ready = false; c.configured = false; c.attempt = 0; c.lastTry = 0; c.failedLogged = false; }	// o HUD foi recarregado

		DWORD now = GetTickCount();
		if (c.lastTry != 0 && now - c.lastTry < 2500) return false;		// da tempo ao carregamento
		if (c.attempt >= npaths * 2)
		{
			if (!c.failedLogged) { c.failedLogged = true; _MESSAGE("ERRO: %s nao carregou no HUD com nenhum dos caminhos", c.holder); }
			return false;
		}
		const char *path = paths[c.attempt % npaths];
		GFxValue args[2];
		args[0].SetString(c.holder);
		args[1].SetNumber((double)c.depth);
		bool okCreate = v->Invoke("_root.createEmptyMovieClip", nullptr, args, 2);
		GFxValue p;
		p.SetString(path);
		bool okLoad = v->Invoke((std::string("_root.") + c.holder + ".loadMovie").c_str(), nullptr, &p, 1);
		_MESSAGE("ESD: %s: a carregar '%s' no HUD (criar=%d, loadMovie=%d)", c.holder, path, okCreate ? 1 : 0, okLoad ? 1 : 0);
		c.attempt++;
		c.lastTry = now;
		return false;
	}
}
