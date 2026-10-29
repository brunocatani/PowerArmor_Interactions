#pragma once
#include "mechanism/Frame.h"
#include <ROCK/Abi.h>
namespace RE { class NiTransform; class NiAVObject; }
namespace rock_pa_interactions::authored_scene {
using geo::Frame;
std::optional<Frame> read(const RE::NiTransform&) noexcept;
std::optional<Frame> read(const rock::api::Transform&) noexcept;
rock::api::Transform encode(const Frame&) noexcept;
void assign(RE::NiTransform&,const Frame&) noexcept;
RE::NiAVObject* find(RE::NiAVObject*,std::string_view);
// Bethesda's normal world update dispatches the scene owner's collision
// wrapper. A null NiUpdateData explicitly bypasses it in FO4VR.
bool supportsCollisionUpdate(RE::NiAVObject*) noexcept;
void updateWorldAndCollision(RE::NiAVObject*) noexcept;
bool ready() noexcept;
}
