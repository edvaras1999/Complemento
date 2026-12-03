#include <SKSE.h>
#include <SKSE/DebugLog.h>
#include <SKSE/PapyrusFunctions.h>

#include "Papyrus.h"
#include "Needs.h"
#include "Settings.h"
#include "Debuff.h"
#include "Widget.h"
#include "Food.h"
#include "Animations.h"
#include "Activation.h"
#include "Messages.h"
#include <Skyrim/Forms/TESObjectREFR.h>
#include <Skyrim/Forms/PlayerCharacter.h>
#include <Skyrim/Forms/TESForm.h>
#include <cmath>
#include <windows.h>
#include <SKSE/PapyrusInvoke.h>
#include <Skyrim/SkyrimVM.h>

//========================================================
// Funcoes nativas usadas pelos scripts do ESD (ESDUtility.psc e _ESDMCM.psc).
// Nomes e comportamento lidos do ESDPlugin.dll original.
//========================================================
namespace
{
	// GetBasicNeeds(string typeName): valor atual (hungry / thirsty / sleepiness / bodyhealth)
	float N_GetBasicNeeds(BSFixedString typeName)
	{
		UInt32 type;
		if (!Needs::TypeFromName(typeName.c_str(), type))
			return 0.0f;
		return Needs::Get(type);
	}

	// SetBasicNeeds(string typeName, float value): so age se a necessidade estiver ativada
	void N_SetBasicNeeds(BSFixedString typeName, float value)
	{
		UInt32 type;
		if (!Needs::TypeFromName(typeName.c_str(), type))
			return;
		ESDSettings::Core s = ESDSettings::GetCore();
		bool enabled = (type == Needs::kHungry && s.hungry) || (type == Needs::kThirsty && s.thirsty) ||
					   (type == Needs::kSleepy && s.sleepiness) || (type == Needs::kBody && s.bodyHealth);
		if (enabled)
		{
			Needs::Set(type, value, true);
			Debuff::QueueRefresh(type);
		}
	}

	// ModBasicNeeds(string typeName, float value): soma ao valor atual e devolve o resultado.
	// Para bodyhealth o valor e multiplicado por fWashBodyInterval (1440 = um ciclo, como diz o ESDUtility.psc).
	float N_ModBasicNeeds(BSFixedString typeName, float value)
	{
		UInt32 type;
		if (!Needs::TypeFromName(typeName.c_str(), type))
			return 0.0f;
		ESDSettings::Core s = ESDSettings::GetCore();
		bool enabled = (type == Needs::kHungry && s.hungry) || (type == Needs::kThirsty && s.thirsty) ||
					   (type == Needs::kSleepy && s.sleepiness) || (type == Needs::kBody && s.bodyHealth);
		if (!enabled)
			return Needs::Get(type);

		if (type == Needs::kBody)
			value *= s.washBodyInterval;

		Needs::ValueData data;
		for (int i = 0; i < 8; i++) data.v[i] = 0.0f;
		int idx = (type == Needs::kHungry) ? 0 : (type == Needs::kThirsty) ? 1 : (type == Needs::kSleepy) ? 2 : 3;
		data.v[idx] = value;
		Needs::ModMask(type, data, true);
		Debuff::QueueRefresh(type);
		return Needs::Get(type);
	}


	// IsTeammateFavor(): no original pergunta ao jogador se esta num "favor" de um companheiro.
	// Sem equivalente conhecido na LE: devolve false (nao esta), o que deixa os scripts seguirem.
	bool N_IsTeammateFavor()
	{
		return false;
	}

	// GetHeadingAngle(from, to): angulo (graus, -180..180) entre a direcao em que "from" olha e a direcao de "from" para "to"
	float N_GetHeadingAngle(TESObjectREFR *from, TESObjectREFR *to)
	{
		if (!from || !to) return -180.0f;
		const double kPi = 3.14159265358979323846;
		double ang = atan2((double)(to->pos.x - from->pos.x), (double)(to->pos.y - from->pos.y)) - (double)from->rot.z;
		while (ang > kPi) ang -= 2.0 * kPi;
		while (ang < -kPi) ang += 2.0 * kPi;
		return (float)(ang * 180.0 / kPi);
	}

	// ShowMessage(chave): mostra uma das mensagens do ESD (os scripts usam sCanNotDoIt e sBarrelGetEmpty)
	void N_ShowMessage(BSFixedString messageType)
	{
		if (messageType.c_str())
			Messages::Show(messageType.c_str());
	}

	class TakeMealsTask : public TaskDelegate
	{
		UInt32 m_id;
	public:
		TakeMealsTask(UInt32 id) : m_id(id) {}
		virtual void Run() override { Food::OnEquip(m_id); }
		virtual void Dispose() override { delete this; }
	};

	// TakeMeals(form): como se o jogador tivesse acabado de consumir o item (usado ao ensinar um alimento novo)
	void N_TakeMeals(TESForm *form)
	{
		if (!form) return;
		const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
		const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
		if (task)
			task->AddTask(new TakeMealsTask(form->formID));
	}


	// _ActionAnimationsMCM: Register(), GetSetting(nome), SetSetting(nome, valor)
	void N_AARegister() {}
	float N_AAGetSetting(BSFixedString name)
	{
		return ESDSettings::GetFloat(name.c_str(), 0.0f);
	}
	void N_AASetSetting(BSFixedString name, float value)
	{
		if (ESDSettings::SetFloat(name.c_str(), value))
			ESDSettings::Save();
	}


	//-----------------------------------------------------------
	// Activation Animations: funcoes nativas que os scripts do mod esperam da DLL (versao de teste, segura).
	// IMPORTANTE: estas funcoes correm na thread dos scripts; tudo o que mexe no jogador ou no objeto
	// (variaveis e eventos de animacao, ativacao) e feito numa tarefa da thread principal do jogo.
	//-----------------------------------------------------------
	typedef _NativeFunction<TESObjectREFR, bool, TESObjectREFR *, bool>		ActivateNative;
	typedef _NativeFunction<TESObjectREFR, void, BSFixedString, SInt32>	SetVarIntNative;
	typedef _NativeFunction<TESObjectREFR, void, BSFixedString, float>		SetVarFloatNative;

	UInt32 g_pickTarget = 0;
	DWORD  g_pickTime = 0;

	TESObjectREFR *AsRef(UInt32 id)
	{
		TESForm *f = id ? LookupFormByID(id) : NULL;
		if (f && (f->formType == FormType::Reference || f->formType == FormType::Character))
			return static_cast<TESObjectREFR *>(f);
		return NULL;
	}

	class PickUpTask : public TaskDelegate
	{
		UInt32 m_target, m_activator;
	public:
		PickUpTask(UInt32 t, UInt32 a) : m_target(t), m_activator(a) {}
		virtual void Run() override
		{
			TESObjectREFR *target = AsRef(m_target), *activator = AsRef(m_activator);
			if (!target || !activator || !g_skyrimVM) return;
			VMState *state = g_skyrimVM->GetState();
			if (!state) return;
			ActivateNative *fn = (ActivateNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "Activate");
			if (!fn || !fn->Validate(state)) { _MESSAGE("ESD: [ativacao] nao encontrei ObjectReference.Activate"); return; }
			_MESSAGE("ESD: [ativacao] PickUpObj: a ativar %08X", m_target);
			(*fn)(state, 0, target, activator, true);
		}
		virtual void Dispose() override { delete this; }
	};

	class PlayStateTask : public TaskDelegate
	{
		int m_state; float m_speed;
	public:
		PlayStateTask(int s, float sp) : m_state(s), m_speed(sp) {}
		virtual void Run() override
		{
			if (!g_thePlayer || !g_skyrimVM) return;
			VMState *state = g_skyrimVM->GetState();
			if (!state) return;
			SetVarIntNative *setInt = (SetVarIntNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "SetAnimationVariableInt");
			SetVarFloatNative *setFloat = (SetVarFloatNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "SetAnimationVariableFloat");
			if (!setInt || !setInt->Validate(state) || !setFloat || !setFloat->Validate(state))
			{
				_MESSAGE("ESD: [ativacao] nao encontrei SetAnimationVariableInt/Float (assinatura diferente); nao posso tocar a animacao");
				return;
			}
			_MESSAGE("ESD: [ativacao] a por iESDActivateAnimsState=%d", m_state);
			(*setInt)(state, 0, (TESObjectREFR *)g_thePlayer, BSFixedString("iESDActivateAnimsState"), (SInt32)m_state);
			(*setFloat)(state, 0, (TESObjectREFR *)g_thePlayer, BSFixedString("fESDPlayBackSpeed"), m_speed);
			bool door = (m_state == 10 || m_state == 11 || (m_state >= 32 && m_state <= 35));
			const char *ev = door ? "ESDInteractionsDoorStart" : "ESDInteractionsStart";
			bool ok = Animations::SendEvent(ev);
			_MESSAGE("ESD: [ativacao] estado %d: evento %s %s", m_state, ev, ok ? "enviado" : "recusado pelo jogo");
		}
		virtual void Dispose() override { delete this; }
	};

	void QueueTask(TaskDelegate *t)
	{
		const SKSEPlugin *plugin = SKSEPlugin::GetSingleton();
		const SKSETaskInterface *task = plugin ? plugin->GetInterface<SKSETaskInterface>() : NULL;
		if (task) task->AddTask(t); else delete t;
	}

	// bool RegisterForInteractionAnimation(ObjectReference obj, int perkType)
	// Teste: com iActivationForceState > 0 poe a variavel iESDActivateAnimsState e envia o evento de inicio (na thread principal).
	// Caso contrario devolve false e o script faz a ativacao normal por PickUpObj.
	bool N_ActRegister(TESObjectREFR *obj, SInt32 perkType)
	{
		if (!obj || !g_thePlayer) return false;

		if (ESDSettings::GetFloat("bActivationLog", 1.0f) != 0.0f)
		{
			TESForm *base = obj->baseForm;
			float dx = obj->pos.x - g_thePlayer->pos.x, dy = obj->pos.y - g_thePlayer->pos.y, dz = obj->pos.z - g_thePlayer->pos.z;
			_MESSAGE("ESD: [ativacao] obj=%08X base=%08X tipo=%d perk=%d dist=%.0f dz=%.0f", obj->formID, base ? base->formID : 0,
				base ? (int)base->formType : -1, (int)perkType, sqrtf(dx * dx + dy * dy), dz);
		}

		int forced = (int)ESDSettings::GetFloat("iActivationForceState", 0.0f);
		if (!Animations::CanPlayNow()) return false;
		int chosen = forced;
		if (chosen <= 0 && ESDSettings::GetFloat("bActivationAuto", 1.0f) != 0.0f && g_skyrimVM)
		{
			VMState *state = g_skyrimVM->GetState();
			chosen = state ? Activation::Choose(state, obj, (int)perkType) : 0;
		}
		if (chosen <= 0) return false;
		QueueTask(new PlayStateTask(chosen, ESDSettings::GetFloat("fActivationSpeed", 1.0f)));
		return true;
	}

	// PickUpObj(target, activator): ativacao normal do objeto, na thread principal
	void N_ActPickUp(TESObjectREFR *target, TESObjectREFR *activator)
	{
		if (!target || !activator) return;
		DWORD now = GetTickCount();
		if (target->formID == g_pickTarget && now - g_pickTime < 1000) return;		// trava de seguranca contra ciclos
		g_pickTarget = target->formID;
		g_pickTime = now;
		QueueTask(new PickUpTask(target->formID, activator->formID));
	}

	void N_ActFixAngle(TESObjectREFR *ref, float angle) {}		// so e chamada durante uma animacao (ainda nao ha)
	void N_ActUnregister() {}
	void N_ActStartUp(SInt32 mask) {}
	void N_ActCleanUp() {}
	void N_ActUpdateFeature() {}

	float N_GetESDSetting(BSFixedString name)
	{
		return ESDSettings::GetFloat(name.c_str(), 0.0f);
	}

	BSFixedString N_GetESDSettingString(BSFixedString name)
	{
		std::string s = ESDSettings::GetString(name.c_str(), "");
		return BSFixedString(s.c_str());
	}

	void N_SetESDSetting(BSFixedString name, float value)
	{
		if (ESDSettings::SetFloat(name.c_str(), value))
		{
			ESDSettings::Save();
			Widget::QueueConfigure();
		}
		else
			_MESSAGE("ESD papyrus: definicao desconhecida: %s", name.c_str());
	}
}

bool Papyrus::RegisterFunctions(VMState *state)
{
	SKSEScript::RegisterFunction("ESDUtility", "GetBasicNeeds", &N_GetBasicNeeds, state);
	SKSEScript::RegisterFunction("ESDUtility", "SetBasicNeeds", &N_SetBasicNeeds, state);
	SKSEScript::RegisterFunction("ESDUtility", "ModBasicNeeds", &N_ModBasicNeeds, state);
	SKSEScript::RegisterFunction("ESDUtility", "IsTeammateFavor", &N_IsTeammateFavor, state);
	SKSEScript::RegisterFunction("ESDUtility", "GetHeadingAngle", &N_GetHeadingAngle, state);
	SKSEScript::RegisterFunction("ESDUtility", "ShowMessage", &N_ShowMessage, state);
	SKSEScript::RegisterFunction("ESDUtility", "TakeMeals", &N_TakeMeals, state);
	SKSEScript::RegisterFunction("_ActionAnimationsMCM", "Register", &N_AARegister, state);
	SKSEScript::RegisterFunction("_ActionAnimationsMCM", "GetSetting", &N_AAGetSetting, state);
	SKSEScript::RegisterFunction("_ActionAnimationsMCM", "SetSetting", &N_AASetSetting, state);
	SKSEScript::RegisterFunction("_ActivationAnimationPreScript", "RegisterForInteractionAnimation", &N_ActRegister, state);
	SKSEScript::RegisterFunction("_ActivateAnimationPlayScript", "PickUpObj", &N_ActPickUp, state);
	SKSEScript::RegisterFunction("_ActivateAnimationPlayScript", "FixAngle", &N_ActFixAngle, state);
	SKSEScript::RegisterFunction("_ActivateAnimationPlayScript", "UnregisterForInteractionAnimation", &N_ActUnregister, state);
	SKSEScript::RegisterFunction("_ActivationAnimMCM", "StartUpKNNAA", &N_ActStartUp, state);
	SKSEScript::RegisterFunction("_ActivationAnimMCM", "CleanUpKNNAA", &N_ActCleanUp, state);
	SKSEScript::RegisterFunction("_ActivationAnimMCM", "UpdateAcivationAnimationsFeature", &N_ActUpdateFeature, state);
	SKSEScript::RegisterFunction("_ESDMCM", "GetESDSetting", &N_GetESDSetting, state);
	SKSEScript::RegisterFunction("_ESDMCM", "GetESDSettingString", &N_GetESDSettingString, state);
	SKSEScript::RegisterFunction("_ESDMCM", "SetESDSetting", &N_SetESDSetting, state);

	_MESSAGE("ESD: funcoes Papyrus registadas");
	return true;
}
