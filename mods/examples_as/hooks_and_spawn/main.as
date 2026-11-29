int landed = 0;
APrimalDinoCharacter@ dodo;

int ticks = 0;
void OnLoad() {
    ark::Hook("Actor.ReceiveTick", function(UObject@ self, ark::Params@ p) {
        ticks++;
        if (ticks <= 2) print("pre-hook ReceiveTick on " + self.GetName() + ", DeltaSeconds " + p.GetFloat("DeltaSeconds"));
        return true;
    });
    ark::Hook("Character.OnLanded", null, function(UObject@ self, ark::Params@ p) {
        landed++;
        print("hook: " + self.GetName() + " landed (#" + landed + "), function " + p.Function.GetName());
    });
    ark::OnNewObject(APrimalDinoCharacter::StaticClass(), function(UObject@ o) {
        print("new dino object: " + o.GetName());
    });
    APrimalCharacter@ me = cast<APrimalCharacter>(ark::GetPlayerPawn());
    if (me is null) { print("not in a world"); return; }
    me.Jump();
    UCharacterMovementComponent@ cm = me.CharacterMovement;
    print("movement mode " + int(cm.MovementMode) + " walking? " + (cm.MovementMode == MOVE_Walking));
    uint before = me.Tags.Num();
    me.Tags.Add(FName("arkml_test"));
    print("tags " + before + " -> " + me.Tags.Num() + ": " + me.Tags[me.Tags.Num() - 1].ToString());
    me.Tags.RemoveAt(me.Tags.Num() - 1);
    print("tags after remove: " + me.Tags.Num());
    FVector at = me.K2_GetActorLocation() + me.GetActorForwardVector() * 500;
    UClass@ cls = ark::LoadClass("/Game/PrimalEarth/Dinos/Dodo/Dodo_Character_BP.Dodo_Character_BP_C");
    @dodo = cast<APrimalDinoCharacter>(ark::SpawnActor(cls, at.X, at.Y, at.Z + 100, 0));
    dodo.SetActorScale3D(FVector(3, 3, 3));
    dodo.TamedName = "Big Dodo";
    string tn = dodo.TamedName;
    print("spawned " + dodo.GetName() + " scale " + dodo.GetActorScale3D().ToString() + " name '" + tn + "'");
}

void OnUnload() {
    print("OnUnload: destroying the dodo");
    if (dodo !is null && dodo.IsValid()) dodo.K2_DestroyActor();
}
