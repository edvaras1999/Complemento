#include <stdio.h>
#include <stdlib.h>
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

	// Variavel global do ActivationAnimations.esp (as do MCM do mod original). local = FormID sem o indice do plugin.
	TESGlobal *AAGlobalPtr(UInt32 local)
	{
		static UInt32 s_mod = 0xFFFFFFFF;
		static bool s_tried = false;
		if (!s_tried)
		{
			s_tried = true;
			TESDataHandler *dh = TESDataHandler::GetSingleton();
			const TESFile *f = dh ? dh->LookupModByName("ActivationAnimations.esp") : NULL;
			if (f) s_mod = (UInt32)f->modIndex;
			else _MESSAGE("ESD: [ativacao] ActivationAnimations.esp nao esta carregado: valores do MCM por omissao");
		}
		if (s_mod == 0xFFFFFFFF) return NULL;
		TESForm *form = LookupFormByID((s_mod << 24) | local);
		if (!form || form->formType != FormType::Global) return NULL;
		return static_cast<TESGlobal *>(form);
	}

	float AAGlobal(UInt32 local, float fallback)
	{
		TESGlobal *g = AAGlobalPtr(local);
		return g ? g->value : fallback;
	}

	// Regras do mod original (percentagem da altura da cabeca virtual, MCM): >120 Jumping, >90 Tiptoe, >60 Standing,
	// >20 Hunching (estado 300), abaixo disso Crouching (estado 1).
	int ByHeight(float dz)
	{
		float head = AAGlobal(0x8BB, 121.5f);		// _ESDHeadPosZ
		if (head < 1.0f) head = 121.5f;
		float pct = dz / head * 100.0f;
		if (pct > AAGlobal(0x8BC, 120.0f)) return 2;		// Jumping
		if (pct > AAGlobal(0x8BD, 90.0f))  return 36;		// Tiptoe
		if (pct > AAGlobal(0x8BE, 60.0f))  return 3;		// Standing
		if (pct > AAGlobal(0x8BF, 20.0f))  return 300;	// Hunching
		return 1;												// Crouching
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
		// colheita / carga de contentores / insetos: altura pelas percentagens do MCM
		case 0x877: case 0x87A: case 0x87C: case 0x87D:									// barril, diversos, saco, arca
		case 0x864: case 0x865:															// insetos terrestres / aquaticos
		case 0x85F:																				// flora (nirnroot)
			return ByHeight(dz);
		}
		return 0;
	}

	// Perks que identificam o tipo de movel sem precisar do nome (que pode vir vazio): tem prioridade sobre as listas.
	int StateForContainerPerk(int perk, VMState *state, TESObjectREFR *obj)
	{
		switch (perk)
		{
		case 0x85E: return (OpenState(state, obj) == 1) ? 16 : 15;		// _DisplayCase: vitrine fechar / abrir
		case 0x878: return 31;												// _CupboardList
		case 0x879: return 29;												// _EndtableList
		case 0x87B: return 30;												// _WardrobeList
		}
		return 0;
	}

	// ---- ActivationMap.txt: regras editaveis pelo jogador (sem recompilar) ----
	// base Skyrim.esm|012EB7 = 36     (um objeto)     perk 0x877 = auto     (uma categoria do mod: ver o catalogo)
	// valor: numero do estado | auto (altura pelo MCM) | none (so ativa, sem animacao)
	std::map<UInt32, int>	g_ovBase;
	std::map<int, int>		g_ovPerk;
	const int kOvAuto = -1, kOvNone = 0;

	std::string Trim(const std::string &in)
	{
		size_t a = in.find_first_not_of(" \t\r\n"), b = in.find_last_not_of(" \t\r\n");
		return (a == std::string::npos) ? std::string() : in.substr(a, b - a + 1);
	}

	int ApplyOverride(int v, float dz) { return (v == kOvAuto) ? ByHeight(dz) : v; }

	void LoadMap()
	{
		g_ovBase.clear(); g_ovPerk.clear();
		FILE *f = fopen("Data\\SKSE\\Plugins\\EatingSleepingDrinking\\ActivationMap.txt", "r");
		if (!f) { _MESSAGE("ESD: [ativacao] sem ActivationMap.txt (regras por omissao)"); return; }
		TESDataHandler *dh = TESDataHandler::GetSingleton();
		char buf[512]; int lineNo = 0, n = 0;
		while (fgets(buf, sizeof(buf), f))
		{
			lineNo++;
			std::string l = buf;
			size_t h = l.find('#'); if (h != std::string::npos) l = l.substr(0, h);
			l = Trim(l);
			if (l.empty()) continue;
			size_t eq = l.find('=');
			if (eq == std::string::npos) { _MESSAGE("ESD: [ativacao] ActivationMap.txt linha %d ignorada (falta '=')", lineNo); continue; }
			std::string lhs = Trim(l.substr(0, eq)), rhs = Trim(l.substr(eq + 1));
			int val;
			std::string rl = Lower(rhs.c_str());
			if (rl == "auto") val = kOvAuto;
			else if (rl == "none" || rl == "nenhuma") val = kOvNone;
			else val = atoi(rhs.c_str());
			size_t sp = lhs.find_first_of(" \t");
			if (sp == std::string::npos) { _MESSAGE("ESD: [ativacao] ActivationMap.txt linha %d ignorada", lineNo); continue; }
			std::string kind = Lower(lhs.substr(0, sp).c_str()), key = Trim(lhs.substr(sp + 1));
			if (kind == "perk")
			{
				g_ovPerk[(int)strtol(key.c_str(), NULL, 0)] = val; n++;
			}
			else if (kind == "base")
			{
				size_t bar = key.find('|');
				UInt32 id;
				if (bar != std::string::npos)
				{
					const TESFile *pf = dh ? dh->LookupModByName(Trim(key.substr(0, bar)).c_str()) : NULL;
					if (!pf) { _MESSAGE("ESD: [ativacao] ActivationMap.txt linha %d: plugin nao carregado", lineNo); continue; }
					id = ((UInt32)pf->modIndex << 24) | ((UInt32)strtoul(key.substr(bar + 1).c_str(), NULL, 16) & 0x00FFFFFF);
				}
				else id = (UInt32)strtoul(key.c_str(), NULL, 16);
				g_ovBase[id] = val; n++;
			}
			else _MESSAGE("ESD: [ativacao] ActivationMap.txt linha %d: tipo '%s' desconhecido", lineNo, kind.c_str());
		}
		fclose(f);
		_MESSAGE("ESD: [ativacao] ActivationMap.txt: %d regras", n);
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
		LoadMap();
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

		int ovr = -2;
		{
			std::map<UInt32, int>::iterator ob = g_ovBase.find(base->formID);
			if (ob != g_ovBase.end()) ovr = ob->second;
			else { std::map<int, int>::iterator op = g_ovPerk.find((int)perkType); if (op != g_ovPerk.end()) ovr = op->second; }
		}
		int early = StateForContainerPerk((int)perkType, state, obj);
		std::map<UInt32, int>::iterator cat = g_category.find(base->formID);
		if (ovr != -2)
			result = ApplyOverride(ovr, dz);
		else if (early != 0)
			result = early;
		else if (cat != g_category.end())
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
		case 23: case 26: case 27: case 30: case 32: case 38: case 39: case 41: case 42: case 45: case 46: case 52:
			// itens no mundo: pergaminho, armadura, livro, ingrediente, diverso, arvore/flora (colheita), arma, municao, chave, pocao, pedra de alma
			if (dist < 200.0f) result = ByHeight(dz);
			break;
		}
		_MESSAGE("ESD: [ativacao] regra: base=%08X tipo=%d perk=%d nome='%s' dist=%.0f dz=%.0f alt=%.0f%%%s -> estado %d", (unsigned)base->formID, type, (int)perkType, name.c_str(), dist, dz, dz / AAGlobal(0x8BB, 121.5f) * 100.0f, (ovr != -2) ? " (mapa)" : (early != 0) ? " (perk)" : ((cat != g_category.end()) ? " (lista)" : ""), result);
		return result;
	}

	// Velocidade de reproducao do MCM: por animacao (_ESDPerkPlayBackSpeed*) e, nos itens/colheitas, o multiplicador _ESDPlaybackSpeedMult.
	float StateSpeed(int state)
	{
		static const UInt32 kId[37] = {
			0, 0x887, 0x888, 0x889, 0x88A, 0x88B, 0x88C, 0x88D, 0x88E, 0x88F, 0x890, 0x891, 0x892, 0x893, 0x894, 0x895, 0x896, 0x897,
			0x898, 0x899, 0x89A, 0x89B, 0x89C, 0x89D, 0x89E, 0x89F, 0x8A0, 0x8A1, 0x8A2, 0x8A3, 0x8A4, 0x8A5, 0x8A6, 0x8A7, 0x8A9, 0x8AA, 0x8C3 };
		UInt32 id = 0;
		if (state == 300) id = 0x886;
		else if (state >= 1 && state <= 36) id = kId[state];
		float v = id ? AAGlobal(id, 1.0f) : 1.0f;
		if (v <= 0.0f) v = 1.0f;
		bool loot = (state == 1 || state == 2 || state == 3 || state == 36 || state == 300);
		if (loot) { float m = AAGlobal(0x8E4, 1.0f); if (m > 0.0f) v *= m; }
		return v;
	}

	// "Forced rotate face forward" do MCM: roda o jogador para o objeto (ObjectReference.SetAngle).
	typedef _NativeFunction<TESObjectREFR, void, float, float, float>	SetAngleNative;
	void FaceObject(VMState *state, TESObjectREFR *obj)
	{
		if (!state || !obj || !g_thePlayer) return;
		if (AAGlobal(0x8E1, 0.0f) == 0.0f && ESDSettings::GetFloat("bActivationFace", 1.0f) == 0.0f) return;		// MCM _ESDFixAngle ou bActivationFace
		SetAngleNative *fn = (SetAngleNative *)SKSEScript::GetFunction(state, TESObjectREFR::kTypeID, "SetAngle");
		if (!fn || !fn->Validate(state)) return;
		const double kPi = 3.14159265358979323846;
		double yaw = atan2((double)(obj->pos.x - g_thePlayer->pos.x), (double)(obj->pos.y - g_thePlayer->pos.y)) * 180.0 / kPi;
		(*fn)(state, 0, (TESObjectREFR *)g_thePlayer, (float)(g_thePlayer->rot.x * 180.0 / kPi), (float)(g_thePlayer->rot.y * 180.0 / kPi), (float)yaw);
	}

	// Momento (segundos, velocidade 1) em que cada animacao chama o evento ESDActivate (anotacao dos hkx do mod original):
	// e ai que o objeto deve ser ativado, nao no inicio da animacao.
	float ActivateTime(int state)
	{
		static const float k[37] = { 0.0f, 0.733f, 0.667f, 0.667f, 0.667f, 0.533f, 0.567f, 0.433f, 0.433f, 0.667f, 0.367f, 0.367f, 2.0f, 0.333f, 0.367f, 0.4f, 0.467f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.3f, 0.333f, 0.333f, 0.5f, 0.5f, 0.5f, 0.5f, 0.667f };
		if (state == 300) return 0.7f;
		if (state == 1000 || state == 1001) return 0.5f;
		if (state >= 0 && state <= 36) return k[state];
		return 0.5f;
	}

	// ultimo objeto interagido (para associar uma animacao dentro do jogo)
	UInt32 g_lastBase = 0;
	int g_lastPerk = 0, g_lastType = 0;
	void RememberLast(UInt32 base, int perk, int type) { g_lastBase = base; g_lastPerk = perk; g_lastType = type; }
	float AAGet(UInt32 local, float fallback) { return AAGlobal(local, fallback); }
	bool AASet(UInt32 local, float value)
	{
		TESGlobal *g = AAGlobalPtr(local);
		if (!g) return false;
		g->value = value;
		return true;
	}
	bool GetLast(UInt32 *base, int *perk, int *type)
	{
		if (!g_lastBase) return false;
		if (base) *base = g_lastBase;
		if (perk) *perk = g_lastPerk;
		if (type) *type = g_lastType;
		return true;
	}

	// Guarda no ActivationMap.txt a regra "ultimo objeto -> estado" (ou "ultima categoria -> estado") e aplica-a logo.
	std::string g_bindMsg;
	unsigned long g_bindTick = 0;
	bool GetBindMsg(char *out, size_t n, unsigned long *tick)
	{
		if (g_bindMsg.empty()) return false;
		_snprintf(out, n, "%s", g_bindMsg.c_str()); out[n - 1] = 0;
		if (tick) *tick = g_bindTick;
		return true;
	}

	bool BindLast(bool perkLevel, int state, char *msg, size_t n)
	{
		if (!g_lastBase) { _snprintf(msg, n, "Ainda nao interagiste com nenhum objeto"); return false; }
		FILE *f = fopen("Data\\SKSE\\Plugins\\EatingSleepingDrinking\\ActivationMap.txt", "a");
		if (!f) { _snprintf(msg, n, "Nao consegui escrever o ActivationMap.txt"); return false; }
		if (perkLevel)
		{
			fprintf(f, "perk 0x%X = %d\t\t# tipo=%d\n", (unsigned)g_lastPerk, state, g_lastType);
			g_ovPerk[g_lastPerk] = state;
			_snprintf(msg, n, "Categoria 0x%X -> estado %d guardada", (unsigned)g_lastPerk, state);
		}
		else
		{
			fprintf(f, "base %08X = %d\t\t# tipo=%d perk=0x%X\n", (unsigned)g_lastBase, state, g_lastType, (unsigned)g_lastPerk);
			g_ovBase[g_lastBase] = state;
			_snprintf(msg, n, "Objeto %08X -> estado %d guardado", (unsigned)g_lastBase, state);
		}
		fclose(f);
		g_bindMsg = msg; g_bindTick = GetTickCount();
		_MESSAGE("ESD: [ativacao] %s", msg);
		return true;
	}

	typedef _NativeFunction<Actor, bool>	IsSneakingNative;
	bool IsPlayerSneaking(VMState *state)
	{
		IsSneakingNative *fn = (IsSneakingNative *)SKSEScript::GetFunction(state, Actor::kTypeID, "IsSneaking");
		if (!fn || !fn->Validate(state)) return false;
		return (*fn)(state, 0, (Actor *)g_thePlayer);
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
