#include "util.as"

bool done = false;
int everyId = 0;
int everyCount = 0;

void OnLoad() {
    print("hello from AngelScript, dir " + ark::ModDir());
    float speed = ark::Config("speed", 2.5f);
    print("config speed = " + speed);
    UClass@ c = AActor::StaticClass();
    print("AActor class: " + c.GetPathName());
    UObject@ w = ark::GetWorld();
    print("world: " + w.GetName());
    FVector v(1, 2, 3);
    FVector v2 = v * 2 + FVector(0.5f, 0, 0);
    print("vector math: " + v2.ToString() + " size " + v2.Size());
    FString fs = "привет";
    string back = fs;
    print("FString roundtrip: " + back + " len " + fs.Len());
    FName n("PlayerPawnTest_Female_C");
    print("FName: " + n.ToString() + " none? " + n.IsNone());
    print("util: " + Twice(21));
    ark::Delay(2, function() { print("timer fired after 2 s"); });
    everyId = ark::Every(1, function() {
        everyCount++;
        print("every #" + everyCount);
        if (everyCount == 3) ark::Cancel(everyId);
    });
}

void OnTick(float dt) {
    if (done) return;
    APawn@ pawn = cast<APawn>(ark::GetPlayerPawn());
    if (pawn is null) return;
    done = true;
    FVector loc = pawn.K2_GetActorLocation();
    print("pawn " + pawn.GetName() + " (" + pawn.GetClass().GetName() + ") at " + loc.ToString());
    APrimalCharacter@ pc = cast<APrimalCharacter>(pawn);
    UCharacterMovementComponent@ cm = pc.CharacterMovement;
    print("MaxWalkSpeed " + cm.MaxWalkSpeed + ", health " + pc.MyCharacterStatusComponent.CurrentStatusValues[0]
          + " / " + pc.MyCharacterStatusComponent.MaxStatusValues[0]);
    APawn@ p2 = UGameplayStatics::GetPlayerPawn(pawn, 0);
    print("UGameplayStatics::GetPlayerPawn is the same pawn: " + (p2 is pawn));
    array<AActor@> dinos;
    UGameplayStatics::GetAllActorsOfClass(pawn, APrimalDinoCharacter::StaticClass(), dinos);
    print("dinos in the world: " + dinos.length());
    if (dinos.length() > 0) {
        APrimalDinoCharacter@ d = cast<APrimalDinoCharacter>(dinos[0]);
        print("first dino " + d.GetName() + " at " + d.K2_GetActorLocation().ToString() + " tags " + d.Tags.Num());
    }
    AActor@ notADino = cast<APrimalDinoCharacter>(pawn);
    print("cast player to dino gives null: " + (notADino is null));
    UObject@ nothing = null;
    print("next line throws (expected):");
    print(nothing.GetName());
}
