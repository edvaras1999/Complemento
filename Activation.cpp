#include <SKSE.h>
#include <SKSE/DebugLog.h>
#include <SKSE/PapyrusInvoke.h>
#include <Skyrim/SkyrimVM.h>
#include <Skyrim/Forms/TESForm.h>
#include <Skyrim/Forms/TESObjectREFR.h>
#include <Skyrim/Forms/PlayerCharacter.h>
#include <cmath>
#include <cstring>
#include <string>

#include "Activation.h"
#include "Settings.h"
#include "ActivationForms.h"
#include <Skyrim/FileIO/TESFile.h>
#include <Skyrim/Forms/TESGlobal.h>
#include <Skyrim/FileIO/TESDataHandler.h>
#include <map>

namespace
{
	std::map<UInt32, int> g_category;		// codigo de base -> categoria (ActivationForms)

	typedef _NativeFunction<TESObjectREFR, SInt32>	GetOpenStateNative;
	typedef _NativeFunction<TESObjectREFR, bool>	IsLockedNative;

	std::string Lower(const char *s)
	{
		std::string r(s ? s : "");
		for (size_t i = 0; i < r.size(); i++) if (r[i] >= 'A' && r[i] <= 'Z') r[i] = (char)(r[i] + 32);
		return r;
	}

	bool Has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

	int OpenState(VMState *state, TESObjectREFR *obj)
	{
		GetOpenStateNative *fn = (GetOpenStateNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "GetOpenState");
		if (!fn || !fn->Validate(state)) return 0;
		return (int)(*fn)(state, 0, obj);		// 1 aberto, 2 a abrir, 3 fechado, 4 a fechar
	}

	bool Locked(VMState *state, TESObjectREFR *obj)
	{
		IsLockedNative *fn = (IsLockedNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "IsLocked");
		if (!fn || !fn->Validate(state)) return false;
		return (*fn)(state, 0, obj);
	}

	// Altura do objeto em relacao aos pes do jogador: baixo -> agachar, medio -> de pe, alto -> pontas dos pes
	int ByHeight(float dz)
	{
		if (dz > 100.0f) return 36;		// Tiptoe
		if (dz < 30.0f) return 1;		// Croucnhing
		return 3;						// Standing
	}

	// Lado em que o jogador esta em relacao a frente do objeto (positivo = do lado da frente)
	float FrontSide(TESObjectREFR *obj)
	{
		float yaw = obj->rot.z;
		float fx = sinf(yaw), fy = cosf(yaw);
		return (g_thePlayer->pos.x - obj->pos.x) * fx + (g_thePlayer->pos.y - obj->pos.y) * fy;
	}

	int DoorState(VMState *state, TESObjectREFR *obj)
	{
		if (Locked(state, obj)) return 0;							// trancada: a ativacao normal trata da fechadura
		int open = OpenState(state, obj);							// 1 aberto, 2 a abrir, 3 fechado, 4 a fechar, 0 sem estado (porta de carga)
		bool closed = (open == 0 || open == 3 || open == 4);
		bool front = FrontSide(obj) > 0.0f;
		if (closed) return front ? 34 : 32;							// abrir: puxar (34) ou empurrar (32, animacao base)
		return front ? 33 : 35;										// fechar: puxar (33) ou empurrar (35)
	}

	int ActivatorState(VMState *state, TESObjectREFR *obj, const std::string &name, float dz)
	{
		if (Has(name, "lever"))			return (dz > 60.0f) ? 27 : 25;			// alavanca: Up / Front
		if (Has(name, "pull chain") || Has(name, "chain")) return (dz < 0.0f) ? 6 : 5;
		if (Has(name, "pull bar") || Has(name, "pullbar"))	return (dz < 0.0f) ? 8 : 7;
		if (Has(name, "button"))		return 4;
		if (Has(name, "pillar"))		return 9;
		if (Has(name, "wheel"))
		{
			if (Has(name, "hole")) return 22;
			if (Has(name, "small")) return 21;
			if (Has(name, "medium") || Has(name, "middle")) return 20;
			if (Has(name, "large")) return 17;
			return 20;
		}
		if (Has(name, "display case") || Has(name, "displaycase"))
			return (OpenState(state, obj) == 1) ? 16 : 15;
		if (Has(name, "cage"))
			return (OpenState(state, obj) == 1) ? 14 : 13;
		if (Has(name, "shrine") || Has(name, "altar") || Has(name, "pray"))	return 12;
		return 0;
	}

	// Angulo (graus, -180..180) entre a frente do objeto e a direcao do objeto para o jogador
	float RelAngle(TESObjectREFR *obj)
	{
		const double kPi = 3.14159265358979323846;
		double ang = atan2((double)(g_thePlayer->pos.x - obj->pos.x), (double)(g_thePlayer->pos.y - obj->pos.y)) - (double)obj->rot.z;
		while (ang > kPi) ang -= 2.0 * kPi;
		while (ang < -kPi) ang += 2.0 * kPi;
		return (float)(ang * 180.0 / kPi);
	}

	int StateForCategory(int cat, TESObjectREFR *obj, float dz)
	{
		float a = RelAngle(obj);
		switch (cat)
		{
		case ActivationForms::kLever:
			if (dz > 80.0f) return 27;				// LeverUp
			if (dz < -40.0f) return 28;				// LeverDown
			if (a >= -45.0f && a <= 45.0f) return 25;	// LeverFront
			if (a >= 135.0f || a <= -135.0f) return 26;	// LeverBack
			return (a > 0.0f) ? 23 : 24;			// LeverLeft / LeverRight
		case ActivationForms::kButton:		return 4;
		case ActivationForms::kChain:		return (dz < 0.0f) ? 6 : 5;
		case ActivationForms::kBar:			return (dz < 0.0f) ? 8 : 7;
		case ActivationForms::kPillar:		return 9;
		case ActivationForms::kWheelSmall:	return 21;
		case ActivationForms::kWheelMedium:	return 20;
		case ActivationForms::kWheelLarge:
			if (a >= -45.0f && a <= 45.0f) return 17;
			return (a > 0.0f) ? 18 : 19;
		case ActivationForms::kShrine:		return 12;
		case ActivationForms::kLowItem:
		case ActivationForms::kContainer:	return ByHeight(dz);
		}
		return 0;
	}

	// perkType passado pelas perks do mod (constantes dos PRKF): identifica o tipo de objeto
	int StateForPerk(int perk, VMState *state, TESObjectREFR *obj, float dz)
	{
		switch (perk)
		{
		case 0x858: return StateForCategory(ActivationForms::kLever, obj, dz);			// PerkLever
		case 0x85C: return 4;															// PerkButton
		case 0x851: return StateForCategory(ActivationForms::kChain, obj, dz);			// PullChain
		case 0x852: return StateForCategory(ActivationForms::kBar, obj, dz);			// PullBar
		case 0x84F: return 9;															// PerkPazzlePillar
		case 0x855: return 20;															// PerkPuzzleWheel (as listas escolhem o tamanho)
		case 0x85A: return 12;															// PerkPray
		case 0x857: return (OpenState(state, obj) == 1) ? 14 : 13;						// PerkCage
		case 0x84E: return (OpenState(state, obj) == 1) ? 11 : 10;						// PerkDoorBolt (porta de barra)
		}
		return 0;
	}
}

namespace Activation
{
	void Init()
	{
		g_category.clear();
		TESDataHandler *dh = TESDataHandler::GetSingleton();
		if (!dh) return;
		for (int i = 0; i < ActivationForms::kCount; i++)
		{
			const ActivationForms::Entry &e = ActivationForms::kEntries[i];
			const TESFile *f = dh->LookupModByName(e.plugin);
			if (!f) continue;
			g_category[((UInt32)f->modIndex << 24) | e.id] = e.category;
		}
		_MESSAGE("ESD: [ativacao] %u objetos classificados pelas listas do Immersive Interactions", (unsigned)g_category.size());
	}

	int Choose(VMState *state, TESObjectREFR *obj, int perkType)
	{
		if (!state || !obj || !obj->baseForm || !g_thePlayer) return 0;
		TESForm *base = obj->baseForm;
		std::string name = Lower(base->GetName());
		float dz = obj->pos.z - g_thePlayer->pos.z;
		float dx = obj->pos.x - g_thePlayer->pos.x, dy = obj->pos.y - g_thePlayer->pos.y;
		float dist = sqrtf(dx * dx + dy * dy);
		int type = (int)base->formType;
		int result = 0;

		std::map<UInt32, int>::iterator cat = g_category.find(base->formID);
		if (cat != g_category.end())
			result = StateForCategory(cat->second, obj, dz);
		else if ((result = StateForPerk((int)perkType, state, obj, dz)) != 0)
			;
		else
		switch (type)
		{
		case 29:	// porta
			result = DoorState(state, obj);
			break;
		case 28:	// contentor
			if (Has(name, "wardrobe"))									result = 30;
			else if (Has(name, "end table") || Has(name, "endtable") || Has(name, "nightstand")) result = 29;
			else if (Has(name, "cupboard") || Has(name, "cabinet") || Has(name, "dresser")) result = 31;
			else result = ByHeight(dz);
			break;
		case 24: case 25:	// ativador / ativador falante (alavancas, correntes, botoes...)
			result = ActivatorState(state, obj, name, dz);
			break;
		case 43: case 62:	// cadaver (NPC)
			result = 1;
			break;
		case 23: case 26: case 27: case 30: case 32: case 41: case 42: case 45: case 46: case 52:
			// itens no mundo: pergaminho, armadura, livro, ingrediente, diverso, arma, municao, chave, pocao, pedra de alma
			if (dist < 200.0f) result = ByHeight(dz);
			break;
		}
		_MESSAGE("ESD: [ativacao] regra: tipo=%d nome='%s' dist=%.0f dz=%.0f%s -> estado %d", type, name.c_str(), dist, dz, (cat != g_category.end()) ? " (lista)" : "", result);
		return result;
	}

	// Poe o estado na variavel global ESD_ActivationState (as condicoes DAR "ValueEqualTo" escolhem a animacao por ela).
	void SetStateGlobal(int state)
	{
		static UInt32 s_id = 0;
		static bool s_warned = false;
		if (!s_id)
		{
			TESDataHandler *dh = TESDataHandler::GetSingleton();
			const TESFile *f = dh ? dh->LookupModByName("ESD_ActivationState.esp") : NULL;
			if (!f) { if (!s_warned) { s_warned = true; _MESSAGE("ESD: [ativacao] ESD_ActivationState.esp nao esta carregado: o DAR nao consegue escolher a animacao"); } return; }
			s_id = ((UInt32)f->modIndex << 24) | 0x800;
		}
		TESForm *form = LookupFormByID(s_id);
		if (!form || form->formType != FormType::Global)
		{
			if (!s_warned) { s_warned = true; _MESSAGE("ESD: [ativacao] nao encontrei a variavel global %08X", s_id); }
			return;
		}
		static_cast<TESGlobal *>(form)->value = (float)state;
	}
}
