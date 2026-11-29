#pragma native "bool APrimalCharacter::IsAlive() const" "_ZNK16APrimalCharacter7IsAliveEv"
#pragma native "float APrimalCharacter::GetMaxHealth() const" "_ZNK16APrimalCharacter12GetMaxHealthEv"
#pragma native "float AActor::GetDistanceTo(const AActor@) const" "_ZNK6AActor13GetDistanceToEPKS_"
#pragma native "float FMath::ClampAngle(float, float, float)" "_ZN5FMath10ClampAngleEfff"
#pragma native "FString FMath::FormatIntToHumanReadable(int)" "_ZN5FMath24FormatIntToHumanReadableEi"

void OnLoad() {
    print("ClampAngle(-90, 0, 45) = " + FMath::ClampAngle(-90, 0, 45));
    string s = FMath::FormatIntToHumanReadable(1234567);
    print("FormatIntToHumanReadable(1234567) = " + s);
    APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
    if (me is null) return;
    print("native IsAlive " + me.IsAlive() + ", GetMaxHealth " + me.GetMaxHealth());
    array<AActor@> dinos;
    UGameplayStatics::GetAllActorsOfClass(me, APrimalDinoCharacter::StaticClass(), dinos);
    for (uint i = 0; i < dinos.length() && i < 3; i++)
        print("distance to " + dinos[i].GetName() + ": " + me.GetDistanceTo(dinos[i]));
}
