#include <SKSE.h>
#include <SKSE/PluginAPI.h>
#include <SKSE/DebugLog.h>
#include <SKSE/SKSEEvents.h>
#include <Skyrim/Forms/Actor.h>
#include <windows.h>

#include "Needs.h"
#include "Settings.h"
#include "Papyrus.h"
#include "Food.h"
#include "Messages.h"
#include "Debuff.h"
#include "Widget.h"
#include "Overlay.h"
#include "Khaos.h"
#include "Activity.h"
#include "Expression.h"
#include "Hotkeys.h"
#include "Animations.h"
#include "Activation.h"
#include "Events.h"
#include "Effects.h"
#include "Perf.h"
#include <string>
#include <cstring>
#include <Skyrim/Events/ScriptEvent.h>
#include <Skyrim/Events/MenuEvent.h>
#include <Skyrim/Menus/MenuManager.h>
#include <Skyrim/Menus/UIStringHolder.h>
#include <cstring>
#include <Skyrim/Forms/PlayerCharacter.h>

namespace
{
	const UInt32 kUniqueId = 0x4553444C;		// 'ESDL'

	//-------------------------------------------------------
	// tarefa periodica: corre na thread principal do jogo
	//-------------------------------------------------------
	// Modo seguro (Settings.json, iSafeMode): soma de bits para isolar problemas ao carregar o save.
	// 1 = sem menus (widgets e mensagens); 2 = sem eventos (equipar, contentores, mods, acoes, sono); 4 = sem o fio de fundo; 8 = sem refrescar os debuffs; 16 = sem ler as animacoes de ativacao
	bool Safe(int bit) { return (((int)ESDSettings::GetFloat("iSafeMode", 0.0f)) & bit) != 0; }

	// Os menus (widgets e mensagens) abrem so alguns segundos depois de o save carregar: abri-los no proprio carregamento parava o HDT.
	volatile LONG g_openPending = 0;
	DWORD g_openAt = 0;

	volatile LONG g_updQueued = 0, g_sampQueued = 0;		// evita acumular tarefas quando o jogo esta em pausa ou a carregar

	class UpdateTask : public TaskDelegate
	{
	public:
		virtual void Run()
		{
			InterlockedExchange(&g_updQueued, 0);
			Perf::Scope p(Perf::kNeeds);
			Needs::Update();
			if (g_openPending)
			{
				if ((int)(GetTickCount() - g_openAt) >= 0) { g_openPending = 0; _MESSAGE("ESD: a abrir os menus (apos o carregamento)"); Widget::Open(); Overlay::Open(); }
			}
			else Widget::Watchdog();
		}
		virtual void Dispose() override {}
	};

	UpdateTask g_task;

	class SampleTask : public TaskDelegate
	{
	public:
		virtual void Run() override { InterlockedExchange(&g_sampQueued, 0); Perf::Scope p(Perf::kSample); Activity::Sample(); Expression::Tick(); Animations::Tick(); }
		virtual void Dispose() override {}
	};

	SampleTask g_sampleTask;

	// a cada segundo: amostra a atividade (passos); a cada 5 segundos: passagem do tempo das necessidades
	DWORD WINAPI Worker(LPVOID)
	{
		int n = 0;
		for (;;)
		{
			Sleep(1000);
			const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
			const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
			if (!task) continue;
			if (InterlockedCompareExchange(&g_sampQueued, 1, 0) == 0)
				task->AddTask(&g_sampleTask);
			if (++n % 5 == 0 && InterlockedCompareExchange(&g_updQueued, 1, 0) == 0)
				task->AddTask(&g_task);
			if (n % 60 == 0)
				Perf::LogAndReset();
		}
		return 0;
	}

	//-------------------------------------------------------
	// equipar comida/bebida (TESEquipEvent). Layout 32 bits: ator, item base, ref original, id unico, equipado
	//-------------------------------------------------------
	struct ESDEquipEvent
	{
		TESObjectREFR	*reference;		// 00
		UInt32			baseObject;		// 04
		UInt32			originalRefr;	// 08
		UInt16			uniqueId;		// 0C
		UInt8			equipped;		// 0E
		UInt8			pad0F;
	};

	class EquipTask : public TaskDelegate
	{
		UInt32 m_id;
	public:
		EquipTask(UInt32 id) : m_id(id) {}
		virtual void Run() override { Food::OnEquip(m_id); }
		virtual void Dispose() override { delete this; }
	};

	class EquipSink : public BSTEventSink<TESEquipEvent>
	{
	public:
		EventResult ReceiveEvent(TESEquipEvent *evn, BSTEventSource<TESEquipEvent> *src) override
		{
			const ESDEquipEvent *e = (const ESDEquipEvent *)evn;
			if (e && e->equipped && e->baseObject && g_thePlayer && e->reference == (TESObjectREFR *)g_thePlayer)
			{
				const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
				const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
				if (task)
					task->AddTask(new EquipTask(e->baseObject));
			}
			return kEvent_Continue;
		}
	};

	EquipSink g_equipSink;
	bool g_equipSinkAdded = false;

	//-------------------------------------------------------
	// sono: inicio (guarda a duracao) e fecho do menu Dormir/Esperar (repoe o sono)
	//-------------------------------------------------------
	class SleepStartSink : public BSTEventSink<TESSleepStartEvent>
	{
	public:
		EventResult ReceiveEvent(TESSleepStartEvent *evn, BSTEventSource<TESSleepStartEvent> *src) override
		{
			if (evn)
			{
				Needs::SleepStart(evn->endTime - evn->startTime);
				Expression::Clear();
			}
			return kEvent_Continue;
		}
	};

	class WakeTask : public TaskDelegate
	{
	public:
		virtual void Run() override { Needs::SleepMenuClosed(); }
		virtual void Dispose() override { delete this; }
	};

	class MenuSink : public BSTEventSink<MenuOpenCloseEvent>
	{
	public:
		EventResult ReceiveEvent(MenuOpenCloseEvent *evn, BSTEventSource<MenuOpenCloseEvent> *src) override
		{
			if (evn && !evn->opening)
			{
				UIStringHolder *holder = UIStringHolder::GetSingleton();
				if (holder && evn->menuName.c_str() && holder->sleepWaitMenu.c_str() &&
					strcmp(evn->menuName.c_str(), holder->sleepWaitMenu.c_str()) == 0)
				{
					const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
					const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
					if (task)
						task->AddTask(new WakeTask());
				}
			}
			return kEvent_Continue;
		}
	};

	SleepStartSink	g_sleepSink;
	MenuSink		g_menuSink;
	bool			g_sleepSinkAdded = false;
	bool			g_menuSinkAdded = false;

	void AddSleepSinks()
	{
		if (!g_sleepSinkAdded)
		{
			g_sleepStartEventSource.AddEventSink(&g_sleepSink);
			g_sleepSinkAdded = true;
		}
		if (!g_menuSinkAdded)
		{
			MenuManager *mm = MenuManager::GetSingleton();
			if (mm)
			{
				mm->GetMenuOpenCloseEventSource()->AddEventSink(&g_menuSink);
				g_menuSinkAdded = true;
			}
		}
	}

	//-------------------------------------------------------
	// acoes do jogador (golpes, magias, gritos) -> desgaste por atividade
	//-------------------------------------------------------
	class ActionSink : public BSTEventSink<SKSEActionEvent>
	{
	public:
		EventResult ReceiveEvent(SKSEActionEvent *evn, BSTEventSource<SKSEActionEvent> *src) override
		{
			if (evn && g_thePlayer && evn->actor == (Actor *)g_thePlayer)
				Activity::OnAction(evn->type);
			return kEvent_Continue;
		}
	};

	ActionSink						g_actionSink;
	bool							g_actionSinkAdded = false;
	const SKSEMessagingInterface	*g_messaging = nullptr;

	//-------------------------------------------------------
	// itens largados (cama portatil, barril) e pedidos de animacao enviados pelos scripts do ESD
	//-------------------------------------------------------
	class ContainerSink : public BSTEventSink<TESContainerChangedEvent>
	{
	public:
		EventResult ReceiveEvent(TESContainerChangedEvent *evn, BSTEventSource<TESContainerChangedEvent> *src) override
		{
			Perf::Count(Perf::kEvents);
			if (evn && evn->from == 0x14 && evn->to == 0)		// do jogador para o mundo
			{
				static int logged = 0;
				if (logged < 25) { logged++; _MESSAGE("ESD: [largar] evento: item %08X x%u", evn->item, (unsigned)evn->count); }
				Events::OnItemDropped(evn->item);
			}
			return kEvent_Continue;
		}
	};

	class ModAnimTask : public TaskDelegate
	{
		std::string	m_name;
		float		m_num;
	public:
		ModAnimTask(const char *name, float num) : m_name(name ? name : ""), m_num(num) {}
		virtual void Run() override { Animations::PlayTypeNamed((int)(m_num + 0.5f), m_name.c_str()); }
		virtual void Dispose() override { delete this; }
	};

	class ModEventSink : public BSTEventSink<SKSEModCallbackEvent>
	{
	public:
		EventResult ReceiveEvent(SKSEModCallbackEvent *evn, BSTEventSource<SKSEModCallbackEvent> *src) override
		{
			if (evn && evn->eventName.c_str() && !strcmp(evn->eventName.c_str(), "OnESDAnimationEvent"))
			{
				const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
				const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
				if (task)
					task->AddTask(new ModAnimTask(evn->strArg.c_str(), evn->numArg));
			}
			return kEvent_Continue;
		}
	};

	ContainerSink	g_containerSink;
	ModEventSink	g_modSink;
	bool			g_extraSinksAdded = false;

	//-------------------------------------------------------
	// cosave
	//-------------------------------------------------------
	void CosaveSave(SKSESerializationInterface *intfc)	{ Needs::Save(intfc); Effects::Save(intfc); }
	void CosaveLoad(SKSESerializationInterface *intfc)
	{
		UInt32 type, version, length;
		while (intfc->GetNextRecordInfo(&type, &version, &length))
		{
			if (type == Effects::kRecordType) Effects::LoadRecord(intfc, version, length);
			else Needs::LoadRecord(intfc, type, version, length);
		}
	}
	void CosaveRevert(SKSESerializationInterface *)		{ Needs::Revert(); Effects::Revert(); }

	//-------------------------------------------------------
	// mensagens do SKSE
	//-------------------------------------------------------
	void OnMessage(SKSEMessagingInterface::Message *msg)
	{
		if (!msg) return;
		switch (msg->type)
		{
		case SKSEMessagingInterface::kMessage_DataLoaded:
			_MESSAGE("ESD: [arranque] dados carregados; a preparar");
			Khaos::Install();
			Food::FindLists();
			_MESSAGE("ESD: [arranque] listas de alimentos feitas");
			Animations::Init();
			if (!Safe(16)) Activation::Init();
			_MESSAGE("ESD: [arranque] animacoes lidas");
			if (!Safe(1)) { Widget::Register(); Overlay::Register(); }
			_MESSAGE("ESD: [arranque] menus registados");
			if (Safe(2)) { _MESSAGE("ESD: modo seguro: sem eventos"); break; }
			if (!g_equipSinkAdded) { g_equipEventSource.AddEventSink(&g_equipSink); g_equipSinkAdded = true; }
			AddSleepSinks();
			if (!g_extraSinksAdded && g_messaging)
			{
				_MESSAGE("ESD: [arranque] a ligar eventos de contentores e de mod");
				g_containerChangedEventSource.AddEventSink(&g_containerSink);
				BSTEventSource<SKSEModCallbackEvent> *mods = (BSTEventSource<SKSEModCallbackEvent> *)g_messaging->GetEventDispatcher(SKSEMessagingInterface::kDispatcher_ModEvent);
				if (mods) mods->AddEventSink(&g_modSink);
				g_extraSinksAdded = true;
				_MESSAGE("ESD: eventos de contentores e de mod ligados");
			}
			if (!g_actionSinkAdded && g_messaging)
			{
				BSTEventSource<SKSEActionEvent> *src = (BSTEventSource<SKSEActionEvent> *)g_messaging->GetEventDispatcher(SKSEMessagingInterface::kDispatcher_ActionEvent);
				if (src) { src->AddEventSink(&g_actionSink); g_actionSinkAdded = true; _MESSAGE("ESD: eventos de acao ligados"); }
			}
			break;
		case SKSEMessagingInterface::kMessage_PreLoadGame:
			Needs::SetReady(false);
			break;
		case SKSEMessagingInterface::kMessage_PostLoadGame:
		case SKSEMessagingInterface::kMessage_NewGame:
			if (!Food::HasLists()) Food::FindLists();
			AddSleepSinks();
			Activity::Reset();
			Needs::ResyncClock();				// nao aplicar o tempo passado antes do carregamento
			Needs::SetReady(true);
			if (!Safe(8)) Debuff::QueueRefresh(Needs::kAll);
			if (!Safe(1)) { g_openAt = GetTickCount() + 5000; g_openPending = 1; }
			break;
		}
	}
}

class ESDPluginMain : public SKSEPlugin
{
public:
	virtual bool InitInstance() override
	{
		if (!Requires(kSKSEVersion_1_7_1, SKSETaskInterface::Version_2, SKSEPapyrusInterface::Version_1,
			SKSESerializationInterface::Version_1, SKSEMessagingInterface::Version_1))
		{
			gLog << "ERROR: your skse version is too old." << std::endl;
			return false;
		}

		SetName("ESDPlugin");
		SetVersion(1);
		return true;
	}

	virtual bool OnLoad() override
	{
		SKSEPlugin::OnLoad();

		const SKSEPapyrusInterface *papyrus = GetInterface(SKSEPapyrusInterface::Version_1);
		if (papyrus)
			papyrus->Register(&Papyrus::RegisterFunctions);

		const SKSESerializationInterface *ser = GetInterface(SKSESerializationInterface::Version_1);
		if (ser)
		{
			ser->SetUniqueID(kUniqueId);
			ser->SetRevertCallback(&CosaveRevert);
			ser->SetSaveCallback(&CosaveSave);
			ser->SetLoadCallback(&CosaveLoad);
		}

		const SKSEMessagingInterface *msg = GetInterface(SKSEMessagingInterface::Version_1);
		g_messaging = msg;
		if (msg)
			msg->RegisterListener("SKSE", &OnMessage);

		_MESSAGE("");
		return true;
	}

	virtual void OnModLoaded() override
	{
		_MESSAGE("ESD: [arranque] OnModLoaded");
		Needs::Init();
		ESDSettings::Load();
		Messages::Load();
		if (ESDSettings::GetFloat("bPortHotkeys", 1.0f) != 0.0f)
			Hotkeys::Start();
		if (!Safe(4)) CreateThread(NULL, 0, &Worker, NULL, 0, NULL);
		_MESSAGE("ESD: iSafeMode=%d", (int)ESDSettings::GetFloat("iSafeMode", 0.0f));
	}
} thePlugin;
