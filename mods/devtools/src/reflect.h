// Reading and writing reflected values for the developer panel (UE 4.17 property layouts).
#pragma once
#include <string>
#include <vector>

#include "ue4.h"

namespace reflect {

using ue4::UObject;

UObject* ClassOf(UObject* o);
UObject* Super(UObject* s);

struct Member {
    UObject* field;    // property or function
    UObject* owner;    // class it is declared in
};
// Properties and functions of a class (own first, then each parent).
std::vector<Member> Properties(UObject* cls, bool parents);
std::vector<Member> Functions(UObject* cls, bool parents);

std::string TypeName(UObject* prop);        // "float", "AActor*", "TArray<FName>"...
std::string Format(UObject* prop, const uint8_t* value);  // readable value
bool Editable(UObject* prop);               // Write() understands its type
bool Write(UObject* prop, uint8_t* value, const std::string& text, std::string* err);

UObject* ObjectValue(UObject* prop, const uint8_t* value);  // object / class / weak reference
// Array of object references: its elements (null entries kept out).
bool ObjectArray(UObject* prop, const uint8_t* value, std::vector<UObject*>* out);
int ArrayNum(UObject* prop, const uint8_t* value);  // -1 if not an array

// Function: "ReturnType Name(Type a, Type b)" and whether it takes no parameters (callable as is).
std::string Signature(UObject* fn, bool* noParams);

}  // namespace reflect
