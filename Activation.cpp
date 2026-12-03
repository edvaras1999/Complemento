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

namespace
{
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
		int open = OpenState(state, obj);
		if (open == 0) return 0;
		bool closed = (open == 3 || open == 4);
		bool front = FrontSide(obj) > 0.0f;
		if (closed) return front ? 34 : 0;							// abre para ti: puxar (abrir a empurrar e a ativacao normal)
		return front ? 33 : 35;										// fechar: puxar do lado da frente, empurrar do outro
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
}

namespace Activation
{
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
		_MESSAGE("ESD: [ativacao] regra: tipo=%d nome='%s' dist=%.0f dz=%.0f -> estado %d", type, name.c_str(), dist, dz, result);
		return result;
	}
}
