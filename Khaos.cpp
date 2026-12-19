// Khaos.cpp - painel de controlo no KHA-OS (API v2). Baseado no AnimStance (RunicWheel-style): o KHA-OS chama as funcoes KHAOS_*,
// o painel desenha-se em D3D9 e as teclas sao lidas no mesmo ponto de entrada de input que o AnimStance usa (TESV 1.9.32).
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>
#include <SKSE.h>
#include <SKSE/DebugLog.h>
#include "Khaos.h"
#include "Settings.h"
#include "ActivationStates.h"
#include "Widget.h"

// funcoes do Activation.cpp usadas pelo painel (declaradas aqui para nao puxar os cabecalhos do Papyrus)
namespace Activation
{
	bool GetLast(UInt32 *base, int *perk, int *type);
	float AAGet(UInt32 local, float fallback);
	bool AASet(UInt32 local, float value);
	bool BindLast(bool perkLevel, int state, char *msg, size_t n);
}

// ---- ABI minima (SKSE 1.7.3 / KHA-OS v2 / eventos de input do Skyrim LE) -------------------------------------------------
struct KInputEvent  { void *vtbl; uint32_t device; uint32_t type; KInputEvent *next; const char *control; };
struct KButtonEvent { KInputEvent base; uint32_t scan; float value; float duration; };
struct KHAOS_PluginInfo
{
	unsigned int apiVersion, structSize, flags;
	const char *pluginId, *displayName, *category, *dllName, *originalHotkey, *description;
};
#define KHAOS_API_VERSION 2u
#define KHAOS_API_VERSION_MIN 1u
#define KHAOS_ABI extern "C" __declspec(dllexport)

namespace
{
	// std::max/min chocam com as macros max/min do windows.h
	template<class T> inline T PMax(T a, T b) { return a > b ? a : b; }
	template<class T> inline T PMin(T a, T b) { return a < b ? a : b; }

	const uintptr_t kInputCallsite = 0x00A68F86;	// call do InputEventDispatcher (TESV.exe 1.9.32.0), verificado pelo AnimStance/RunicWheel

	// ---- estado partilhado --------------------------------------------------------------------------------------------------
	CRITICAL_SECTION g_cs;
	volatile LONG g_csInit = 0;
	volatile LONG g_open = 0, g_hosted = 0, g_installed = 0;
	int			g_tab = 0;
	float		g_scroll[4] = { 0, 0, 0, 0 };
	int			g_sel = 0;					// linha selecionada com o teclado
	float		g_mx = -1.f, g_my = -1.f;
	bool		g_click = false;
	int			g_wheel = 0;
	std::vector<int> g_keys;				// teclas por processar (scan codes)
	std::string	g_status;
	DWORD		g_statusAt = 0;
	bool		g_dirty = false;
	int			g_w = 0, g_h = 0;

	struct PanelLock { PanelLock() { EnterCriticalSection(&g_cs); } ~PanelLock() { LeaveCriticalSection(&g_cs); } };

	void InitCs() { if (InterlockedExchange(&g_csInit, 1) == 0) InitializeCriticalSection(&g_cs); }
	void SetStatus(const std::string &s) { g_status = s; g_statusAt = GetTickCount(); }

	bool Readable(const void *p, unsigned n)
	{
		MEMORY_BASIC_INFORMATION mbi;
		if (!p || !VirtualQuery(p, &mbi, sizeof mbi)) return false;
		if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
		return (uintptr_t)p + n <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
	}

	// ---- D3D9: fonte e lote de vertices ---------------------------------------------------------------------------------------
	const int kCell = 32, kGrid = 16, kTex = kCell * kGrid, kFontPx = 24, kSolid = 0x80;
	const float kMinPx = 11.f;
	const DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
	struct PV { float x, y, z, rhw; DWORD c; float u, v; };

	IDirect3DTexture9 *g_tex = NULL;
	IDirect3DDevice9	*g_texDev = NULL;
	float				g_adv[256];
	bool				g_fontTried = false;

	const DWORD kPanel = 0xF2131920, kEdge = 0xFFB89A5A, kGold = 0xFFD9BE7F, kText = 0xFFEDE7D6, kDim = 0xFF9AA3AD;
	const DWORD kRow = 0xB01E2733, kRowSel = 0xE02E4256, kRowHover = 0xD0263446, kGreen = 0xFF8FD18F, kRed = 0xFFE58A8A, kBlue = 0xFF9CC4EA;

	bool BuildFont(IDirect3DDevice9 *dev)
	{
		HDC dc = CreateCompatibleDC(NULL);
		if (!dc) return false;
		BITMAPINFO bi; memset(&bi, 0, sizeof bi);
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = kTex; bi.bmiHeader.biHeight = -kTex;
		bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
		void *bits = NULL;
		HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
		if (!bmp || !bits) { DeleteDC(dc); return false; }
		HGDIOBJ oldBmp = SelectObject(dc, bmp);
		const wchar_t *faces[] = { L"Segoe UI", L"Calibri", L"Trebuchet MS", L"Verdana", L"Arial" };
		HFONT font = NULL;
		for (int i = 0; i < 5; ++i)
		{
			font = CreateFontW(-kFontPx, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, faces[i]);
			if (font) break;
		}
		HGDIOBJ oldFont = font ? SelectObject(dc, font) : NULL;
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(255, 255, 255));
		memset(bits, 0, (size_t)kTex * kTex * 4);
		for (int ch = 0x20; ch < 256; ++ch)
		{
			if (ch == kSolid || (ch >= 0x7F && ch < 0xA0)) { g_adv[ch] = 0; continue; }
			const int cx = (ch % kGrid) * kCell, cy = (ch / kGrid) * kCell;
			wchar_t wc = (wchar_t)ch;
			TextOutW(dc, cx + 4, cy + 2, &wc, 1);
			ABC abc;
			if (GetCharABCWidthsW(dc, wc, wc, &abc)) g_adv[ch] = (float)(abc.abcA + (int)abc.abcB + abc.abcC);
			else { SIZE sz; GetTextExtentPoint32W(dc, &wc, 1, &sz); g_adv[ch] = (float)sz.cx; }
		}
		GdiFlush();
		IDirect3DTexture9 *tex = NULL;
		bool ok = SUCCEEDED(dev->CreateTexture(kTex, kTex, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)) && tex;
		if (ok)
		{
			D3DLOCKED_RECT lr;
			if (SUCCEEDED(tex->LockRect(0, &lr, NULL, 0)))
			{
				const uint32_t *src = (const uint32_t *)bits;
				for (int y = 0; y < kTex; ++y)
				{
					uint32_t *dst = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
					for (int x = 0; x < kTex; ++x)
					{
						const uint32_t p = src[(size_t)y * kTex + x];
						unsigned a = ((p >> 16) & 255); a = PMax<unsigned>(a, (p >> 8) & 255); a = PMax<unsigned>(a, p & 255);
						dst[x] = (a << 24) | 0x00FFFFFFu;
					}
				}
				const int sx = (kSolid % kGrid) * kCell, sy = (kSolid / kGrid) * kCell;
				for (int y = 0; y < kCell; ++y)
				{
					uint32_t *dst = (uint32_t *)((uint8_t *)lr.pBits + (size_t)(sy + y) * lr.Pitch) + sx;
					for (int x = 0; x < kCell; ++x) dst[x] = 0xFFFFFFFFu;
				}
				tex->UnlockRect(0);
			}
			else ok = false;
		}
		if (oldFont) SelectObject(dc, oldFont);
		if (font) DeleteObject(font);
		SelectObject(dc, oldBmp); DeleteObject(bmp); DeleteDC(dc);
		if (!ok && tex) { tex->Release(); tex = NULL; }
		g_tex = tex;
		return ok;
	}

	void ReleaseFont() { if (g_tex) { g_tex->Release(); g_tex = NULL; } g_texDev = NULL; }

	struct PBatch
	{
		std::vector<PV> v;
		void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, DWORD c)
		{
			x0 -= .5f; y0 -= .5f; x1 -= .5f; y1 -= .5f;
			PV a = { x0, y0, 0.f, 1.f, c, u0, v0 }, b = { x1, y0, 0.f, 1.f, c, u1, v0 }, d = { x1, y1, 0.f, 1.f, c, u1, v1 }, e = { x0, y1, 0.f, 1.f, c, u0, v1 };
			v.push_back(a); v.push_back(b); v.push_back(d); v.push_back(a); v.push_back(d); v.push_back(e);
		}
		void rect(float x, float y, float w, float h, DWORD c)
		{
			const float u = ((kSolid % kGrid) * kCell + kCell * .5f) / kTex, t = ((kSolid / kGrid) * kCell + kCell * .5f) / kTex;
			quad(x, y, x + w, y + h, u, t, u, t, c);
		}
		void frame(float x, float y, float w, float h, float t, DWORD c)
		{
			rect(x, y, w, t, c); rect(x, y + h - t, w, t, c); rect(x, y, t, h, c); rect(x + w - t, y, t, h, c);
		}
		void tri(float x0, float y0, float x1, float y1, float x2, float y2, DWORD c)
		{
			const float u = ((kSolid % kGrid) * kCell + kCell * .5f) / kTex, t = ((kSolid / kGrid) * kCell + kCell * .5f) / kTex;
			PV a = { x0 - .5f, y0 - .5f, 0.f, 1.f, c, u, t }, b = { x1 - .5f, y1 - .5f, 0.f, 1.f, c, u, t }, d = { x2 - .5f, y2 - .5f, 0.f, 1.f, c, u, t };
			v.push_back(a); v.push_back(b); v.push_back(d);
		}
		static unsigned char Ch(const std::string &s, size_t i) { return (unsigned char)s[i]; }
		float measure(const std::string &s, float px)
		{
			px = PMax(px, kMinPx);
			const float k = px / kFontPx;
			float w = 0;
			for (size_t i = 0; i < s.size(); ++i) { unsigned c = Ch(s, i); w += g_adv[(c < 0x20) ? '?' : c] * k; }
			return w;
		}
		// texto Latin-1/ASCII com o canto superior esquerdo em (x, y); corta com "..." alem de maxW
		float text(float x, float y, float px, DWORD col, const std::string &s, float maxW = 1e9f)
		{
			px = PMax(px, kMinPx);
			const float k = px / kFontPx;
			const float total = measure(s, px);
			const bool cut = total > maxW;
			const float dotsW = 3 * g_adv['.'] * k;
			float cx = x;
			for (size_t i = 0; i < s.size(); ++i)
			{
				unsigned c = Ch(s, i); if (c < 0x20) c = '?';
				const float adv = g_adv[c] * k;
				if (cut && (cx - x) + adv + dotsW > maxW)
				{
					for (int d = 0; d < 3; ++d) { quad(cx, y, cx + kCell * k, y + kCell * k, (('.' % kGrid) * kCell) / (float)kTex, (('.' / kGrid) * kCell) / (float)kTex, (('.' % kGrid) * kCell + kCell) / (float)kTex, (('.' / kGrid) * kCell + kCell) / (float)kTex, col); cx += g_adv['.'] * k; }
					break;
				}
				const float u0 = ((c % kGrid) * kCell) / (float)kTex, v0 = ((c / kGrid) * kCell) / (float)kTex;
				const float u1 = u0 + kCell / (float)kTex, v1 = v0 + kCell / (float)kTex;
				quad(cx - 4 * k, y - 2 * k, cx - 4 * k + kCell * k, y - 2 * k + kCell * k, u0, v0, u1, v1, col);
				cx += adv;
			}
			return cx - x;
		}
	};

	// ---- linhas do painel ------------------------------------------------------------------------------------------------------
	enum RowType { R_HEADER, R_TOGGLE, R_STEP, R_BUTTON, R_TEXT, R_STATE, R_GTOGGLE, R_GSTEP };
	struct PRow
	{
		int			type;
		std::string	label;
		const char *key;			// chave do Settings.json
		float		step, mn, mx;
		int			id;
		PRow() : type(R_TEXT), key(NULL), step(0), mn(0), mx(0), id(0) {}
	};

	void PHeader(std::vector<PRow> &r, const char *t) { PRow x; x.type = R_HEADER; x.label = t; r.push_back(x); }
	void PText(std::vector<PRow> &r, const std::string &t) { PRow x; x.type = R_TEXT; x.label = t; r.push_back(x); }
	void PTog(std::vector<PRow> &r, const char *label, const char *key)
	{
		if (!ESDSettings::Has(key)) return;
		PRow x; x.type = R_TOGGLE; x.label = label; x.key = key; r.push_back(x);
	}
	void PStep(std::vector<PRow> &r, const char *label, const char *key, float step, float mn, float mx)
	{
		if (!ESDSettings::Has(key)) return;
		PRow x; x.type = R_STEP; x.label = label; x.key = key; x.step = step; x.mn = mn; x.mx = mx; r.push_back(x);
	}
	void PGTog(std::vector<PRow> &r, const char *label, int id, float onValue)
	{
		PRow x; x.type = R_GTOGGLE; x.label = label; x.id = id; x.step = onValue; r.push_back(x);
	}
	void PGStep(std::vector<PRow> &r, const char *label, int id, float step, float mn, float mx)
	{
		PRow x; x.type = R_GSTEP; x.label = label; x.id = id; x.step = step; x.mn = mn; x.mx = mx; r.push_back(x);
	}
	void PBtn(std::vector<PRow> &r, const char *label, int id) { PRow x; x.type = R_BUTTON; x.label = label; x.id = id; r.push_back(x); }

	const char *kTabs[4] = { "Necessidades", "HUD", "Acoes (ESD)", "Ativacao" };

	void BuildRows(int tab, std::vector<PRow> &r)
	{
		r.clear();
		if (tab == 0)
		{
			PHeader(r, "Necessidades ativas");
			PTog(r, "Fome", "bIsEnableHungry"); PTog(r, "Sede", "bIsEnableThirsty"); PTog(r, "Sono", "bIsEnableSleepiness");
			PTog(r, "Saude do corpo", "bIsEnableBodyHealth"); PTog(r, "Corpo sujo", "bIsEnableDirtyBody");
			PHeader(r, "Efeitos e avisos");
			PTog(r, "Barriga a roncar", "bIsEnableHungryGrowl"); PTog(r, "Garrafa vazia", "bIsEnableCovertBottle");
			PTog(r, "Expressoes faciais", "bIsEnableExpression"); PTog(r, "Mensagens", "bIsEnableMessage");
			PTog(r, "Bonus de fome", "bIsEnableHungryBuff"); PTog(r, "Bonus de sede", "bIsEnableThirstyBuff");
			PTog(r, "Bonus de sono", "bIsEnableSleepinessBuff"); PTog(r, "Bonus de saude do corpo", "bIsEnableBodyHealthBuff");
			PHeader(r, "Intensidade e tempos");
			PStep(r, "Intensidade da comida", "fIntensityFoods", 0.1f, 0.1f, 5.f); PStep(r, "Intensidade da bebida", "fIntensityDrinks", 0.1f, 0.1f, 5.f);
			PStep(r, "Intensidade do sono", "fIntensitySleepiness", 0.1f, 0.1f, 5.f); PStep(r, "Intensidade do corpo", "fIntensityBody", 0.1f, 0.1f, 5.f);
			PStep(r, "Refeicoes por dia", "fFoodsTimePerDays", 1.f, 1.f, 10.f); PStep(r, "Bebidas por dia", "fDrinksTimePerDays", 1.f, 1.f, 10.f);
			PStep(r, "Dias ate morrer", "fDayToDie", 1.f, 0.f, 30.f); PStep(r, "Intervalo de lavagem", "fWashBodyInterval", 1.f, 1.f, 30.f);
			PStep(r, "Duracao da expressao", "fExpressionDuration", 5.f, 5.f, 120.f);
		}
		else if (tab == 1)
		{
			PHeader(r, "Widget principal");
			PTog(r, "Mostrar", "bIsEnableWidgetPrimary");
			PStep(r, "Transparencia", "fPrimaryAlpha", 5.f, 0.f, 100.f); PStep(r, "Posicao X", "fPrimaryPosX", 10.f, -1200.f, 1200.f);
			PStep(r, "Posicao Y", "fPrimaryPosY", 10.f, -1200.f, 1200.f); PStep(r, "Escala", "fPrimaryScale", 5.f, 20.f, 250.f);
			PHeader(r, "Widget secundario");
			PTog(r, "Mostrar", "bIsEnableWidgetSecondary");
			PStep(r, "Transparencia", "fSecondaryAlpha", 5.f, 0.f, 100.f); PStep(r, "Posicao X", "fSecondaryPosX", 10.f, -1200.f, 1200.f);
			PStep(r, "Posicao Y", "fSecondaryPosY", 10.f, -1200.f, 1200.f); PStep(r, "Escala", "fSecondaryScale", 5.f, 20.f, 250.f);
			PHeader(r, "Icones");
			PTog(r, "Icone de fome", "bIsEnableHungryIcon"); PTog(r, "Icone de sede", "bIsEnableThirstyIcon"); PTog(r, "Icone de sono", "bIsEnableSleepinessIcon");
			PHeader(r, "Mensagens");
			PTog(r, "Mensagens ao centro", "bMessageCentered"); PStep(r, "Segundos no ecra", "fMessageSeconds", 0.5f, 1.f, 12.f);
			PStep(r, "Desvio vertical", "fMessageOffsetY", 10.f, -400.f, 400.f);
		}
		else if (tab == 2)
		{
			PHeader(r, "Animacoes de comer e beber (0 = desligada)");
			PStep(r, "Comer em pe", "EatFoodStand", 1.f, 0.f, 3.f); PStep(r, "Comer sentado", "EatFoodSit", 1.f, 0.f, 3.f); PStep(r, "Comer a andar", "EatFoodMove", 1.f, 0.f, 3.f);
			PStep(r, "Beber em pe", "DrinkStand", 1.f, 0.f, 3.f); PStep(r, "Beber sentado", "DrinkSit", 1.f, 0.f, 3.f); PStep(r, "Beber a andar", "DrinkMove", 1.f, 0.f, 3.f);
			PHeader(r, "Animacoes por acao");
			PTog(r, "Ler livros", "bBooksAnim"); PTog(r, "Ler notas", "bNotesAnim"); PTog(r, "Ao equipar", "bPlayEquipped"); PTog(r, "Ao receber", "bPlayGetting");
			PTog(r, "Beber de fontes de agua", "bDrinkWaterFromWaterSource"); PTog(r, "Encher a garrafa", "bFillWaterBottle"); PTog(r, "Fazer toalhas", "bMakeTowels");
			PTog(r, "Lavar o corpo", "bWashBody"); PTog(r, "Acampar (saco-cama)", "bBedrollCamping"); PTog(r, "Absorver alma de dragao", "bAbsorbDragonSoul");
			PTog(r, "Beber de barris", "bDrinkWaterFromBarrel"); PTog(r, "Forcar animacoes", "bForcedPlayingAnimations"); PTog(r, "Ativar animacoes do porte", "bPortAnimations");
		}
		else
		{
			PHeader(r, "Ativacao de objetos");
			PTog(r, "Animacoes automaticas", "bActivationAuto"); PTog(r, "Virar para o objeto", "bActivationFace");
			PTog(r, "Sem animacao se agachado", "bActivationNoSneak"); PTog(r, "Registar no log", "bActivationLog");
			PStep(r, "Velocidade", "fActivationSpeed", 0.05f, 0.25f, 3.f);
			PHeader(r, "Regras do mod original (antigo MCM)");
			PGStep(r, "Altura da cabeca (HeadPosZ)", 0x8BB, 1.f, 60.f, 220.f);
			PGStep(r, "Jumping a partir de (% da altura)", 0x8BC, 5.f, 0.f, 300.f); PGStep(r, "Tiptoe a partir de (%)", 0x8BD, 5.f, 0.f, 300.f);
			PGStep(r, "Standing a partir de (%)", 0x8BE, 5.f, 0.f, 300.f); PGStep(r, "Hunching a partir de (%)", 0x8BF, 5.f, 0.f, 300.f);
			PGStep(r, "Velocidade das animacoes de item (x)", 0x8E4, 0.05f, 0.25f, 4.f);
			PGTog(r, "Virar para o objeto (MCM)", 0x8E1, 6.f); PGTog(r, "Forcar terceira pessoa", 0x8C4, 1.f);
			PGTog(r, "Sem animacao com arma na mao", 0x9C7, 1.f); PGTog(r, "Animacao em portas trancadas", 0x8B3, 1.f);
			PHeader(r, "Associar animacao ao ultimo objeto");
			UInt32 base = 0; int perk = 0, type = 0;
			char buf[160];
			if (Activation::GetLast(&base, &perk, &type)) { _snprintf(buf, sizeof buf, "Ultimo objeto: base %08X  tipo %d  perk 0x%X", (unsigned)base, type, (unsigned)perk); }
			else _snprintf(buf, sizeof buf, "Ainda sem objeto: interage com um e volta aqui");
			buf[sizeof buf - 1] = 0;
			PText(r, buf);
			const int st = (int)ESDSettings::GetFloat("iActivationForceState", 0.0f);
			_snprintf(buf, sizeof buf, "Estado de teste: %s", st > 0 ? ActivationStates::Name(st) : "automatico");
			buf[sizeof buf - 1] = 0;
			PText(r, buf);
			PBtn(r, "Guardar: este objeto usa o estado de teste", 1);
			PBtn(r, "Guardar: toda a categoria usa o estado de teste", 2);
			PHeader(r, "Estado de teste (clica para escolher; interage com o objeto)");
			PRow a; a.type = R_STATE; a.label = "Automatico (sem teste)"; a.id = 0; r.push_back(a);
			for (int i = 0; i < ActivationStates::kCount; ++i)
			{
				PRow s; s.type = R_STATE; s.id = ActivationStates::kStates[i];
				_snprintf(buf, sizeof buf, "%d  %s", s.id, ActivationStates::Name(s.id)); buf[sizeof buf - 1] = 0;
				s.label = buf; r.push_back(s);
			}
		}
	}

	bool PSelectable(const PRow &r) { return r.type == R_TOGGLE || r.type == R_STEP || r.type == R_BUTTON || r.type == R_STATE || r.type == R_GTOGGLE || r.type == R_GSTEP; }

	void Changed(const char *key)
	{
		g_dirty = true;
		if (!key) return;
		if (strstr(key, "Widget") || strstr(key, "Primary") || strstr(key, "Secondary") || strstr(key, "Icon") || strstr(key, "Message")) Widget::QueueConfigure();
	}

	void ToggleKey(const char *key) { ESDSettings::SetFloat(key, ESDSettings::GetFloat(key, 0.f) != 0.f ? 0.f : 1.f); Changed(key); }
	void GToggle(const PRow &r) { Activation::AASet((UInt32)r.id, Activation::AAGet((UInt32)r.id, 0.f) != 0.f ? 0.f : r.step); g_dirty = true; }
	void GStep(const PRow &r, int dir)
	{
		float st = r.step > 0 ? r.step : 1.f;
		float v = Activation::AAGet((UInt32)r.id, 0.f) + dir * st;
		v = PMax(r.mn, PMin(r.mx, v));
		v = floorf(v / st + 0.5f) * st;
		Activation::AASet((UInt32)r.id, v);
	}
	void StepKey(const PRow &r, int dir)
	{
		float v = ESDSettings::GetFloat(r.key, 0.f) + dir * r.step;
		v = PMax(r.mn, PMin(r.mx, v));
		v = floorf(v / (r.step > 0 ? r.step : 1.f) + 0.5f) * (r.step > 0 ? r.step : 1.f);
		ESDSettings::SetFloat(r.key, v); Changed(r.key);
	}

	void DoBind(bool perkLevel)
	{
		const int st = (int)ESDSettings::GetFloat("iActivationForceState", 0.0f);
		if (st <= 0) { SetStatus("Escolhe primeiro um estado de teste e interage com o objeto"); return; }
		char msg[160];
		const bool ok = Activation::BindLast(perkLevel, st, msg, sizeof msg);
		msg[sizeof msg - 1] = 0;
		SetStatus(msg);
		if (ok) { ESDSettings::SetFloat("iActivationForceState", 0.f); g_dirty = true; }
	}

	void Activate(const PRow &r)
	{
		if (r.type == R_TOGGLE) ToggleKey(r.key);
		else if (r.type == R_GTOGGLE) GToggle(r);
		else if (r.type == R_GSTEP) GStep(r, +1);
		else if (r.type == R_STEP) StepKey(r, +1);
		else if (r.type == R_BUTTON) DoBind(r.id == 2);
		else if (r.type == R_STATE)
		{
			const int cur = (int)ESDSettings::GetFloat("iActivationForceState", 0.0f);
			ESDSettings::SetFloat("iActivationForceState", (r.id == cur) ? 0.f : (float)r.id);
			g_dirty = true;
			char msg[96]; _snprintf(msg, sizeof msg, r.id ? "Estado de teste: %d" : "Estado de teste desligado", r.id); msg[sizeof msg - 1] = 0;
			SetStatus(msg);
		}
	}

	struct PGeo
	{
		float s, px, py, pw, ph, headH, tabH, rowH, contentY, contentH, footH;
	};
	PGeo MakeGeo(int w, int h)
	{
		PGeo g;
		g.s = PMax(0.6f, PMin(1.8f, h / 1080.f));
		g.pw = PMin((float)w - 40.f, 1060.f * g.s); g.ph = PMin((float)h - 40.f, 820.f * g.s);
		g.px = (w - g.pw) * .5f; g.py = (h - g.ph) * .5f;
		g.headH = 64.f * g.s; g.tabH = 46.f * g.s; g.rowH = 44.f * g.s; g.footH = 40.f * g.s;
		g.contentY = g.py + g.headH + g.tabH + 8.f * g.s;
		g.contentH = g.py + g.ph - g.footH - g.contentY;
		return g;
	}

	// geometria dos controlos de uma linha
	struct PRowGeo { float x, y, w, h, minusX, plusX, ctlW, valX, valW, pillX; };
	PRowGeo MakeRow(const PGeo &g, float y)
	{
		PRowGeo r;
		r.x = g.px + 24.f * g.s; r.w = g.pw - 48.f * g.s - 14.f * g.s; r.y = y; r.h = g.rowH - 6.f * g.s;
		r.ctlW = 44.f * g.s;
		r.plusX = r.x + r.w - 8.f * g.s - r.ctlW; r.valW = 120.f * g.s;
		r.valX = r.plusX - r.valW - 4.f * g.s; r.minusX = r.valX - 4.f * g.s - r.ctlW;
		r.pillX = r.x + r.w - 8.f * g.s - 96.f * g.s;
		return r;
	}
	bool PIn(float px, float py, float x, float y, float w, float h) { return px >= x && px <= x + w && py >= y && py <= y + h; }

	void CloseMenu()
	{
		if (!InterlockedExchange(&g_open, 0)) return;
		if (g_dirty) { ESDSettings::Save(); g_dirty = false; }
		_MESSAGE("ESD: painel KHA-OS fechado");
	}
	void OpenMenu()
	{
		PanelLock l;
		g_tab = 0; g_sel = 0; g_keys.clear(); g_click = false; g_wheel = 0; g_mx = g_my = -1.f;
		for (int i = 0; i < 4; ++i) g_scroll[i] = 0;
		g_status.clear();
		InterlockedExchange(&g_open, 1);
		_MESSAGE("ESD: painel KHA-OS aberto");
	}
	void ToggleMenu() { if (g_open) { PanelLock l; CloseMenu(); } else OpenMenu(); }

	void EnsureVisible(const PGeo &g, int tab, int rowIndex)
	{
		const float top = rowIndex * g.rowH, bot = top + g.rowH;
		if (top < g_scroll[tab]) g_scroll[tab] = top;
		if (bot > g_scroll[tab] + g.contentH) g_scroll[tab] = bot - g.contentH;
		if (g_scroll[tab] < 0) g_scroll[tab] = 0;
	}

	void SetStates(IDirect3DDevice9 *d, int w, int h)
	{
		d->SetVertexShader(NULL); d->SetPixelShader(NULL); d->SetFVF(kFVF);
		d->SetTexture(0, g_tex); d->SetTexture(1, NULL);
		d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE); d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE); d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE); d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); d->SetRenderState(D3DRS_STENCILENABLE, FALSE); d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		d->SetRenderState(D3DRS_FOGENABLE, FALSE); d->SetRenderState(D3DRS_LIGHTING, FALSE); d->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
		d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID); d->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
		d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
		D3DVIEWPORT9 vp = { 0, 0, (DWORD)w, (DWORD)h, 0.f, 1.f };
		d->SetViewport(&vp);
	}

	// ---- um quadro: processa a entrada e compoe o painel ----------------------------------------------------------------------------
	void PanelFrame(IDirect3DDevice9 *dev, int w, int h, PBatch &b)
	{
		const PGeo g = MakeGeo(w, h);
		std::vector<PRow> rows;
		BuildRows(g_tab, rows);
		const int n = (int)rows.size();
		const float contentTotal = n * g.rowH;
		const float maxScroll = PMax(0.f, contentTotal - g.contentH);

		// teclado (fila preenchida pelo hook)
		std::vector<int> keys; keys.swap(g_keys);
		if (g_sel >= n) g_sel = n - 1;
		if (g_sel < 0) g_sel = 0;
		for (size_t k = 0; k < keys.size(); ++k)
		{
			const int sc = keys[k];
			if (sc == 1) { CloseMenu(); return; }				// Esc
			if (sc == 15 || sc == 209) { g_tab = (g_tab + 1) % 4; g_sel = 0; continue; }	// Tab / PageDown
			if (sc == 201) { g_tab = (g_tab + 3) % 4; g_sel = 0; continue; }				// PageUp
			int dir = 0;
			if (sc == 200) dir = -1; else if (sc == 208) dir = +1;
			if (dir)
			{
				int i = g_sel;
				for (int guard = 0; guard < n; ++guard) { i += dir; if (i < 0 || i >= n) { i = g_sel; break; } if (PSelectable(rows[i])) break; }
				g_sel = i; EnsureVisible(g, g_tab, g_sel);
				continue;
			}
			if (g_sel >= 0 && g_sel < n)
			{
				const PRow &r = rows[g_sel];
				if (sc == 203 && r.type == R_STEP) StepKey(r, -1);
				else if (sc == 205 && r.type == R_STEP) StepKey(r, +1);
				else if (sc == 203 && r.type == R_GSTEP) GStep(r, -1);
				else if (sc == 205 && r.type == R_GSTEP) GStep(r, +1);
				else if ((sc == 203 || sc == 205) && r.type == R_TOGGLE) ToggleKey(r.key);
				else if ((sc == 203 || sc == 205) && r.type == R_GTOGGLE) GToggle(r);
				else if (sc == 28 || sc == 57) Activate(r);
			}
		}

		// roda do rato e clique
		if (g_wheel) { g_scroll[g_tab] += g_wheel * g.rowH * 2.f; g_wheel = 0; }
		if (g_scroll[g_tab] > maxScroll) g_scroll[g_tab] = maxScroll;
		if (g_scroll[g_tab] < 0) g_scroll[g_tab] = 0;
		const float mx = g_mx, my = g_my;
		const bool click = g_click; g_click = false;

		// separadores
		const float tabW = (g.pw - 48.f * g.s) / 4.f;
		const float tabY = g.py + g.headH;
		for (int t = 0; t < 4; ++t)
			if (click && PIn(mx, my, g.px + 24.f * g.s + t * tabW, tabY, tabW - 6.f * g.s, g.tabH - 6.f * g.s)) { g_tab = t; g_sel = 0; g_scroll[t] = 0; return; }
		// fechar
		const float closeX = g.px + g.pw - 44.f * g.s, closeY = g.py + 12.f * g.s, closeS = 32.f * g.s;
		if (click && PIn(mx, my, closeX, closeY, closeS, closeS)) { CloseMenu(); return; }

		// ---- desenho ----
		b.rect(0, 0, (float)w, (float)h, 0x90000000);
		b.rect(g.px, g.py, g.pw, g.ph, kPanel);
		b.frame(g.px, g.py, g.pw, g.ph, 2.f * g.s, kEdge);
		b.text(g.px + 28.f * g.s, g.py + 14.f * g.s, 30.f * g.s, kGold, "Eating, Sleeping, Drinking + Animacoes  -  Controlo");
		b.rect(closeX, closeY, closeS, closeS, kRow); b.frame(closeX, closeY, closeS, closeS, 1.f, kEdge);
		b.text(closeX + 9.f * g.s, closeY + 2.f * g.s, 24.f * g.s, kRed, "X");
		for (int t = 0; t < 4; ++t)
		{
			const float x = g.px + 24.f * g.s + t * tabW;
			const bool hov = PIn(mx, my, x, tabY, tabW - 6.f * g.s, g.tabH - 6.f * g.s);
			b.rect(x, tabY, tabW - 6.f * g.s, g.tabH - 6.f * g.s, t == g_tab ? kRowSel : (hov ? kRowHover : kRow));
			if (t == g_tab) b.frame(x, tabY, tabW - 6.f * g.s, g.tabH - 6.f * g.s, 1.f, kGold);
			b.text(x + 14.f * g.s, tabY + 6.f * g.s, 23.f * g.s, t == g_tab ? kGold : kText, kTabs[t], tabW - 28.f * g.s);
		}

		const float clipTop = g.contentY, clipBot = g.contentY + g.contentH;
		for (int i = 0; i < n; ++i)
		{
			const float y = g.contentY + i * g.rowH - g_scroll[g_tab];
			if (y + g.rowH < clipTop || y > clipBot) continue;
			const PRow &r = rows[i];
			const PRowGeo rg = MakeRow(g, y);
			const float px = 23.f * g.s;
			if (r.type == R_HEADER)
			{
				b.text(rg.x, y + 8.f * g.s, 24.f * g.s, kGold, r.label, rg.w);
				b.rect(rg.x, y + g.rowH - 8.f * g.s, rg.w, 1.f, kEdge);
				continue;
			}
			if (r.type == R_TEXT) { b.text(rg.x + 8.f * g.s, y + 8.f * g.s, px, kDim, r.label, rg.w); continue; }
			const bool hov = PIn(mx, my, rg.x, y, rg.w, rg.h) && my >= clipTop && my <= clipBot;
			const bool sel = (i == g_sel);
			b.rect(rg.x, y, rg.w, rg.h, sel ? kRowSel : (hov ? kRowHover : kRow));
			if (sel) b.frame(rg.x, y, rg.w, rg.h, 1.f, kGold);
			if (r.type == R_TOGGLE || r.type == R_GTOGGLE)
			{
				const bool on = (r.type == R_GTOGGLE) ? (Activation::AAGet((UInt32)r.id, 0.f) != 0.f) : (ESDSettings::GetFloat(r.key, 0.f) != 0.f);
				b.text(rg.x + 14.f * g.s, y + 7.f * g.s, px, kText, r.label, rg.pillX - rg.x - 24.f * g.s);
				b.rect(rg.pillX, y + 5.f * g.s, 88.f * g.s, rg.h - 10.f * g.s, on ? 0xFF2E5A34 : 0xFF5A2E2E);
				b.text(rg.pillX + 18.f * g.s, y + 7.f * g.s, px, on ? kGreen : kRed, on ? "LIGADO" : "DESLIG.");
				if (click && hov) { if (r.type == R_GTOGGLE) GToggle(r); else ToggleKey(r.key); g_sel = i; }
			}
			else if (r.type == R_STEP || r.type == R_GSTEP)
			{
				const float v = (r.type == R_GSTEP) ? Activation::AAGet((UInt32)r.id, 0.f) : ESDSettings::GetFloat(r.key, 0.f);
				char vb[32];
				if (r.step < 1.f) _snprintf(vb, sizeof vb, "%.2f", v); else _snprintf(vb, sizeof vb, "%.0f", v);
				vb[sizeof vb - 1] = 0;
				b.text(rg.x + 14.f * g.s, y + 7.f * g.s, px, kText, r.label, rg.minusX - rg.x - 24.f * g.s);
				b.rect(rg.minusX, y + 4.f * g.s, rg.ctlW, rg.h - 8.f * g.s, kRowSel); b.text(rg.minusX + 15.f * g.s, y + 5.f * g.s, 26.f * g.s, kBlue, "-");
				b.text(rg.valX + (rg.valW - b.measure(vb, px)) * .5f, y + 7.f * g.s, px, kGold, vb);
				b.rect(rg.plusX, y + 4.f * g.s, rg.ctlW, rg.h - 8.f * g.s, kRowSel); b.text(rg.plusX + 13.f * g.s, y + 5.f * g.s, 26.f * g.s, kBlue, "+");
				if (click && my >= clipTop && my <= clipBot)
				{
					if (PIn(mx, my, rg.minusX, y, rg.ctlW, rg.h)) { if (r.type == R_GSTEP) GStep(r, -1); else StepKey(r, -1); g_sel = i; }
					else if (PIn(mx, my, rg.plusX, y, rg.ctlW, rg.h)) { if (r.type == R_GSTEP) GStep(r, +1); else StepKey(r, +1); g_sel = i; }
				}
			}
			else if (r.type == R_BUTTON)
			{
				b.rect(rg.x, y, rg.w, rg.h, hov ? 0xFF35506A : 0xFF2A3F55); b.frame(rg.x, y, rg.w, rg.h, 1.f, kBlue);
				b.text(rg.x + (rg.w - b.measure(r.label, px)) * .5f, y + 7.f * g.s, px, kText, r.label, rg.w);
				if (click && hov) { Activate(r); g_sel = i; }
			}
			else if (r.type == R_STATE)
			{
				const bool cur = ((int)ESDSettings::GetFloat("iActivationForceState", 0.f) == r.id);
				b.text(rg.x + 14.f * g.s, y + 7.f * g.s, px, cur ? kGreen : kText, r.label, rg.w - 120.f * g.s);
				if (cur) b.text(rg.x + rg.w - 110.f * g.s, y + 7.f * g.s, px, kGreen, "EM TESTE");
				if (click && hov) { Activate(r); g_sel = i; }
			}
		}
		// barra de rolagem
		if (maxScroll > 0.f)
		{
			const float bx = g.px + g.pw - 18.f * g.s, th = PMax(30.f * g.s, g.contentH * g.contentH / contentTotal);
			const float ty = clipTop + (g.contentH - th) * (g_scroll[g_tab] / maxScroll);
			b.rect(bx, clipTop, 6.f * g.s, g.contentH, 0x40FFFFFF); b.rect(bx, ty, 6.f * g.s, th, kEdge);
		}
		// rodape
		const float fy = g.py + g.ph - g.footH + 6.f * g.s;
		b.text(g.px + 28.f * g.s, fy, 21.f * g.s, kDim, "Rato ou setas  |  Enter = alterar  |  Tab = separador  |  Esc = fechar");
		if (!g_status.empty() && GetTickCount() - g_statusAt < 6000) b.text(g.px + g.pw * 0.5f, fy, 21.f * g.s, kGreen, g_status, g.pw * 0.5f - 24.f * g.s);
		// ponteiro proprio (quando o cursor do sistema esta escondido)
		CURSORINFO ci; ci.cbSize = sizeof ci;
		if (GetCursorInfo(&ci) && !(ci.flags & CURSOR_SHOWING) && mx >= 0)
		{
			const float s = g.s;
			b.tri(mx - 1 * s, my - 1 * s, mx - 1 * s, my + 24 * s, mx + 17 * s, my + 17 * s, 0xFF000000);
			b.tri(mx, my, mx, my + 21 * s, mx + 14 * s, my + 15 * s, 0xFFFFFFFF);
		}
	}

	// ---- input: bloqueia o jogo enquanto o painel esta aberto (mesmo ponto que o AnimStance) ----------------------------------------
	typedef void (__thiscall *SendEventsFn)(void *self, KInputEvent **head);
	SendEventsFn g_previous = NULL;

	void HandleEvent(const KInputEvent *e)
	{
		if (e->type != 0) return;
		const KButtonEvent *b = (const KButtonEvent *)e;
		if (!Readable(b, sizeof(KButtonEvent))) return;
		if (b->value == 0.f || b->duration != 0.f) return;		// so a primeira pressao
		if (e->device != 0) return;
		PanelLock l;
		g_keys.push_back((int)b->scan);
	}

	void __fastcall InputHook(void *self, void *, KInputEvent **head)
	{
		if (!g_previous) return;
		if (g_open && head)
		{
			int guard = 0;
			for (const KInputEvent *e = *head; e && Readable(e, sizeof(KInputEvent)) && guard < 64; e = e->next, ++guard) HandleEvent(e);
			KInputEvent *none = NULL;
			g_previous(self, &none);						// o jogo nao ve nenhuma tecla; a lista real fica intacta
			return;
		}
		if (head)
		{
			const int hot = (int)ESDSettings::GetFloat("iPanelKey", 0.0f);
			if (hot > 0)
			{
				int guard = 0;
				for (const KInputEvent *e = *head; e && Readable(e, sizeof(KButtonEvent)) && guard < 64; e = e->next, ++guard)
				{
					if (e->type != 0 || e->device != 0) continue;
					const KButtonEvent *b = (const KButtonEvent *)e;
					if (b->value != 0.f && b->duration == 0.f && b->scan == (uint32_t)hot) ToggleMenu();
				}
			}
		}
		g_previous(self, head);
	}

	bool InstallHook()
	{
		if (g_installed) return true;
		uint8_t *site = (uint8_t *)kInputCallsite;
		if (!Readable(site, 5) || site[0] != 0xE8) { _MESSAGE("ESD: painel KHA-OS: ponto de input invalido; o jogo nao sera bloqueado com o painel aberto"); return false; }
		const int32_t oldDisp = *(int32_t *)(site + 1);
		void *dest = (void *)((uintptr_t)site + 5 + oldDisp);
		if (!Readable(dest, 1)) return false;
		g_previous = (SendEventsFn)dest;
		DWORD old = 0;
		if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old)) { g_previous = NULL; return false; }
		*(int32_t *)(site + 1) = (int32_t)((uintptr_t)&InputHook - ((uintptr_t)site + 5));
		DWORD unused = 0;
		VirtualProtect(site, 5, old, &unused);
		FlushInstructionCache(GetCurrentProcess(), site, 5);
		InterlockedExchange(&g_installed, 1);
		_MESSAGE("ESD: painel KHA-OS: captura de teclas ligada");
		return true;
	}
}

void Khaos::Install() { InitCs(); InstallHook(); }

// ---- KHA-OS plugin API v2 --------------------------------------------------------------------------------------------------------------
KHAOS_ABI bool KHAOS_Query(KHAOS_PluginInfo *info)
{
	if (!info || info->structSize < sizeof(KHAOS_PluginInfo) || info->apiVersion < KHAOS_API_VERSION_MIN) return false;
	InitCs();
	info->apiVersion = KHAOS_API_VERSION; info->structSize = sizeof(KHAOS_PluginInfo); info->flags = 0;
	info->pluginId = "esd.animations.le"; info->displayName = "ESD + Animacoes LE";
	info->category = "Gameplay"; info->dllName = "ESDPlugin.dll";
	static char hk[16];
	const int hot = (int)ESDSettings::GetFloat("iPanelKey", 0.0f);
	if (hot > 0) _snprintf(hk, sizeof hk, "DIK_%d", hot); else _snprintf(hk, sizeof hk, "None");
	hk[sizeof hk - 1] = 0;
	info->originalHotkey = hk;
	info->description = "Necessidades, HUD, animacoes de acoes e de ativacao (substitui o MCM)";
	return true;
}
KHAOS_ABI void KHAOS_SetHosted(bool hosted)
{
	InitCs();
	InterlockedExchange(&g_hosted, hosted ? 1 : 0);
	if (!hosted) { PanelLock l; CloseMenu(); }
	_MESSAGE(hosted ? "ESD: KHA-OS ligado" : "ESD: KHA-OS desligado");
}
KHAOS_ABI void KHAOS_ToggleMenu() { InitCs(); ToggleMenu(); }
KHAOS_ABI bool KHAOS_IsMenuOpen() { return g_open != 0; }

KHAOS_ABI void KHAOS_RenderFrame(void *hwnd, void *device, int width, int height)
{
	(void)hwnd;
	if (!g_open || !device || width < 640 || height < 480) return;
	InitCs();
	PanelLock l;
	IDirect3DDevice9 *dev = (IDirect3DDevice9 *)device;
	g_w = width; g_h = height;
	if (g_texDev != dev) { ReleaseFont(); g_fontTried = false; g_texDev = dev; }
	if (!g_tex)
	{
		if (g_fontTried) return;
		g_fontTried = true;
		if (!BuildFont(dev)) { _MESSAGE("ESD: painel KHA-OS: nao foi possivel criar a fonte"); CloseMenu(); return; }
	}
	PBatch b; b.v.reserve(4096);
	PanelFrame(dev, width, height, b);
	if (b.v.empty()) return;
	IDirect3DStateBlock9 *sb = NULL;
	if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
	sb->Capture();
	const bool began = SUCCEEDED(dev->BeginScene());
	SetStates(dev, width, height);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(b.v.size() / 3), &b.v[0], sizeof(PV));
	if (began) dev->EndScene();
	sb->Apply();
	sb->Release();
}

KHAOS_ABI bool KHAOS_ProcessWndProc(void *hwnd, unsigned int msg, uintptr_t wp, intptr_t lp)
{
	if (!g_open) return false;
	if (msg == 0x0008 /*WM_KILLFOCUS*/ || (msg == 0x001C /*WM_ACTIVATEAPP*/ && wp == 0)) { InitCs(); PanelLock l; CloseMenu(); return false; }
	if (msg < 0x0200 || msg > 0x020E) return false;			// nao e mensagem de rato
	InitCs();
	PanelLock l;
	RECT rc; float sx = 1.f, sy = 1.f;
	if (hwnd && GetClientRect((HWND)hwnd, &rc) && rc.right > 0 && rc.bottom > 0 && g_w > 0) { sx = (float)g_w / rc.right; sy = (float)g_h / rc.bottom; }
	if (msg == 0x020A /*WM_MOUSEWHEEL*/)
	{
		const int delta = (int16_t)((wp >> 16) & 0xFFFF);
		g_wheel += (delta > 0) ? -1 : 1;
		return true;
	}
	g_mx = (float)(int16_t)(lp & 0xFFFF) * sx;
	g_my = (float)(int16_t)((lp >> 16) & 0xFFFF) * sy;
	if (msg == 0x0201 /*WM_LBUTTONDOWN*/) g_click = true;
	return true;
}
