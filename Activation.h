#pragma once

#include <SKSE.h>

// Escolha automatica do estado iESDActivateAnimsState para cada objeto ativado (animacoes de ativacao).
// Regras por tipo de objeto, na linha da ESDAnimationResponse::Evaluate da DLL original (versao 1: heuristicas
// simples sobre o tipo, o nome, o estado da porta e a posicao relativa; os valores 1..36 sao os do OAR).
class VMState;
class TESObjectREFR;

namespace Activation
{
	int Choose(VMState *state, TESObjectREFR *obj, int perkType);		// 0 = sem animacao
}
