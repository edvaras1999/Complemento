#pragma once

// HUD do ESD: menu Scaleform com o KNNWidgetMeter.swf (o mesmo do original), que mostra fome, sede e sono.
// Funcoes do Flash e formulas das percentagens lidas de esd::WidgetHandler no ESDPlugin.dll original.
class GFxMovieView;

namespace Widget
{
	// um SWF carregado dentro do HUD Menu do jogo (em vez de um menu proprio, que parava o HDT)
	struct HudClip
	{
		const char	*holder;		// nome do MovieClip criado em _root do HUD
		const char	*probe;			// variavel (relativa ao holder) que so existe depois de o SWF carregar
		int			depth;
		void		*view;
		int			attempt;
		unsigned long lastTry;
		bool		ready, configured, failedLogged;
	};
	GFxMovieView *HudView();
	bool HudEnsure(HudClip &c, const char *const *paths, int npaths);

	void Register();			// regista o menu no jogo (chamar apos o carregamento dos dados)
	void Open();				// abre o widget se estiver ativado nas definicoes
	void QueueConfigure();		// reaplica posicao, escala, transparencia e visibilidade (por exemplo apos mudar o MCM)
	void QueueUpdate();
	void Watchdog();			// reabre um widget ativado que o jogo tenha fechado (chamar a cada poucos segundos)
	void ToggleUserHidden();	// esconde/mostra os widgets a pedido do jogador (tecla mantida)			// atualiza os valores mostrados (fome, sede, sono)
}
