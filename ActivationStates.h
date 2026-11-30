#pragma once
// Estados iESDActivateAnimsState e nomes das animacoes (lidos das configuracoes do OAR do pacote de ativacao)
namespace ActivationStates
{
	static const int kStates[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 33, 34, 35, 36, 300, 1000, 1001 };
	static const int kCount = 38;
	inline const char *Name(int s)
	{
		switch (s)
		{
		case 1: return "Croucnhing";
		case 2: return "Jumping";
		case 3: return "Standing";
		case 4: return "DweButton";
		case 5: return "PullChain";
		case 6: return "LowPullChain";
		case 7: return "PullBar";
		case 8: return "LowPullBar";
		case 9: return "PuzzlePillar";
		case 10: return "DoorBarOpen";
		case 11: return "DoorBarClose";
		case 12: return "Praying";
		case 13: return "CageOpen";
		case 14: return "CageClose";
		case 15: return "DisplayCaseOpen";
		case 16: return "DisplayCaseClose";
		case 17: return "PuzzleWheelLargeFront";
		case 18: return "PuzzleWheelLargeLeft";
		case 19: return "PuzzleWheelLargeRight";
		case 20: return "PuzzleWheelMiddum";
		case 21: return "PuzzleWheelSmall";
		case 22: return "PuzzleWheelHole";
		case 23: return "LeverLeft";
		case 24: return "LeverRight";
		case 25: return "LeverFront";
		case 26: return "LeverBack";
		case 27: return "LeverUp";
		case 28: return "LeverDown";
		case 29: return "Endtable";
		case 30: return "Wardrobe";
		case 31: return "Cupboard";
		case 33: return "DoorPullClose";
		case 34: return "DoorPullOpen";
		case 35: return "DoorPushClose";
		case 36: return "Tiptoe";
		case 300: return "Croucnhing type2";
		case 1000: return "ForcedLockPicking";
		case 1001: return "ForcedLockPickingHigh";
		}
		return "";
	}
}
