#pragma once

#include <SKSE.h>

// Escolha automatica do estado iESDActivateAnimsState para cada objeto ativado (animacoes de ativacao).
// Regras por tipo de objeto, na linha da ESDAnimationResponse::Evaluate da DLL original (versao 1: heuristicas
// simples sobre o tipo, o nome, o estado da porta e a posicao relativa; os valores 1..36 sao os do OAR).
class VMState;
class TESObjectREFR;

namespace Activation
{
	void Init();															// le as listas de objetos por categoria (apos o carregamento dos dados)
	void SetStateGlobal(int state);										// variavel global lida pelas condicoes DAR
	int Choose(VMState *state, TESObjectREFR *obj, int perkType);		// 0 = sem animacao
	float StateSpeed(int state);
	float ActivateTime(int state);
	bool IsPlayerSneaking(VMState *state);
	void RememberLast(UInt32 base, int perk, int type);
	bool GetLast(UInt32 *base, int *perk, int *type);
	float AAGet(UInt32 local, float fallback);		// variaveis globais do ActivationAnimations.esp (as do MCM original)
	bool AASet(UInt32 local, float value);
	bool GetBindMsg(char *out, size_t n, unsigned long *tick);
	bool BindLast(bool perkLevel, int state, char *msg, size_t n);
	void FaceObject(VMState *state, TESObjectREFR *obj);
}
