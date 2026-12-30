#include "VRPivot.h"
#include "Collision/CollisionHandler.h"
#include "Interface/SceneHUD.h"
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cmath>

namespace Thread::VRPivot
{
    namespace
    {
        std::atomic_uint64_t lookUntil{};
        RE::NiPointer<RE::NiNode> room;
        RE::NiPoint3 before{}, written{};
        bool pending{};
        bool Finite(const RE::NiPoint3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
        std::optional<RE::NiPoint3> OrbitShift(const RE::NiPoint3& offset, float yaw)
        {
            if (!Finite(offset) || !std::isfinite(yaw) || offset.SqrLength() > 65536 || std::abs(yaw) > 2.094396f || std::abs(yaw) < 0.0001f)
                return std::nullopt;
            const float c = std::cos(yaw), s = std::sin(yaw);
            const RE::NiPoint3 shift{offset.x - c * offset.x + s * offset.y, offset.y - s * offset.x - c * offset.y, 0};
            return Finite(shift) && shift.SqrLength() <= 4096 ? std::optional{shift} : std::nullopt;
        }
        void Refresh(RE::NiNode* node)
        {
            RE::NiUpdateData update{0.0f, RE::NiUpdateData::Flag::kDirty};
            node->Update(update);
        }
        void Undo(RE::PlayerCharacter* player)
        {
            auto* nodes = player ? player->GetVRNodeData() : nullptr;
            if (pending && nodes && nodes->RoomNode.get() == room.get() &&
                Finite(room->local.translate) && (room->local.translate - written).SqrLength() < 0.000001f) {
                room->local.translate = before;
                Refresh(room.get());
            }
            pending = false;
            room.reset();
        }
        bool Eligible(RE::PlayerCharacter* player)
        {
            auto* ui = RE::UI::GetSingleton();
            return player && Settings::bHasVRIK && Settings::iPOVModeVR == 0 &&
                Collision::CollisionHandler::HasActor(player->GetFormID()) && ui && !ui->GameIsPaused() &&
                !Interface::SceneHUD::GetSingleton().IsFocused() && GetTickCount64() < lookUntil.load();
        }
        struct Look
        {
            static bool Thunk(RE::PlayerInputHandler* self, RE::InputEvent* event)
            {
                const bool accepted = original(self, event);
                if (accepted && event) {
                    auto* stick = event->AsThumbstickEvent();
                    if (stick && stick->QUserEvent() == "Look" && std::isfinite(stick->xValue) && std::abs(stick->xValue) > 0.1f)
                        lookUntil = GetTickCount64() + 150;
                }
                return accepted;
            }
            static inline REL::Relocation<decltype(Thunk)> original;
        };
        struct Camera
        {
            static void Thunk(RE::PlayerCamera* camera)
            {
                auto* player = RE::PlayerCharacter::GetSingleton();
                Undo(player);
                auto* nodes = player ? player->GetVRNodeData() : nullptr;
                const bool eligible = Eligible(player) && nodes && nodes->RoomNode && nodes->HmdNode;
                RE::NiPointer<RE::NiNode> previousRoom{eligible ? nodes->RoomNode.get() : nullptr};
                RE::NiPointer<RE::NiAVObject> previousHmd{eligible ? nodes->HmdNode.get() : nullptr};
                const auto previousWorld = eligible ? previousRoom->world : RE::NiTransform{};
                const auto offset = eligible ? previousHmd->world.translate - previousWorld.translate : RE::NiPoint3{};
                original(camera);
                nodes = player ? player->GetVRNodeData() : nullptr;
                if (!eligible || !Eligible(player) || !nodes || nodes->RoomNode.get() != previousRoom.get() || nodes->HmdNode.get() != previousHmd.get())
                    return;
                const auto& current = previousRoom->world;
                const float yaw = std::remainder(std::atan2(current.rotate.entry[1][0], current.rotate.entry[0][0]) -
                    std::atan2(previousWorld.rotate.entry[1][0], previousWorld.rotate.entry[0][0]), 6.28318530718f);
                const auto shift = OrbitShift(offset, yaw);
                static auto next = std::chrono::steady_clock::time_point{};
                const auto now = std::chrono::steady_clock::now();
                if (now >= next) {
                    logger::info("[SLP_VR_PIVOT] experimental=true yaw_delta={} correction={} shift={},{},{}", yaw, shift.has_value(),
                        shift ? shift->x : 0, shift ? shift->y : 0, shift ? shift->z : 0);
                    next = now + std::chrono::seconds(1);
                }
                auto* parent = previousRoom->parent;
                if (!shift || !parent || !std::isfinite(parent->world.scale) || parent->world.scale < 0.00001f)
                    return;
                const auto localShift = parent->world.rotate.Transpose() * *shift / parent->world.scale;
                if (!Finite(localShift) || localShift.SqrLength() > 16384 || !Finite(previousRoom->local.translate))
                    return;
                room = previousRoom;
                before = room->local.translate;
                written = before + localShift;
                room->local.translate = written;
                Refresh(room.get());
                pending = true;
            }
            static inline REL::Relocation<decltype(Thunk)> original;
        };
    }
    void Initialize()
    {
        if (!REL::Module::IsVR()) return;
        static bool installed{};
        if (installed) return;
        REL::Relocation<std::uintptr_t> look{RE::VTABLE_LookHandler[0]}, camera{RE::VTABLE_PlayerCamera[0]};
        Look::original = look.write_vfunc(1, Look::Thunk);
        Camera::original = camera.write_vfunc(2, Camera::Thunk);
        installed = true;
        logger::info("[SLP_VR_PIVOT] experimental pivot compensation installed; no player-reference relocation");
    }
    void Reset()
    {
        lookUntil = 0;
        pending = false;
        room.reset();
    }
}
