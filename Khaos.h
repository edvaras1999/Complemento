#pragma once
// Painel de controlo do mod no KHA-OS (API v2): substitui o MCM. Desenhado em D3D9 com o dispositivo que o KHA-OS passa.
namespace Khaos
{
	void Install();
	void ToggleLab();		// abre/fecha o laboratorio de animacoes (HUD de teste); a tecla escolhe-se no painel		// liga a captura de teclas (chamar quando os dados do jogo estiverem carregados)
}
