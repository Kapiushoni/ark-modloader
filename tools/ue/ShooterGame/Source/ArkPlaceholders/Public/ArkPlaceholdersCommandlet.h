// Creates editor stand-ins for the game's own assets at the game's /Game paths, so mods can use them
// (derive from PrimalItemResource_Stone, point at Stone_Icon). They are never packed: the game has the real ones.
//
//   UE4Editor-Cmd ShooterGame.uproject -run=ArkPlaceholders -manifest=<placeholders.json> [-force]
//
// The manifest (tools/ue/make_placeholders.py): textures {path, png} and blueprint classes {path, class, parent,
// props} ordered parents first; props are the game's class defaults, already merged down the parent chain.
#pragma once
#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "ArkPlaceholdersCommandlet.generated.h"

UCLASS()
class UArkPlaceholdersCommandlet : public UCommandlet
{
	GENERATED_BODY()
public:
	UArkPlaceholdersCommandlet();
	virtual int32 Main(const FString& Params) override;
};
