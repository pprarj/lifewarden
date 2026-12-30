#pragma once

// The visual and sound effects of Renewal: 184 baked meshes (hand light and link
// 000-033, the spiral at the target's feet 034-071, the sparks 072-167, the glow
// on the chest 168-183) and one sound mix. The hands belong to the gesture; one
// aura per target belongs to the effect and goes on after the gesture is over.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace LFW::Touch
{
	class RenewalFX
	{
		using Point = RE::NiPoint3;
		using Node = RE::NiPointer<RE::NiAVObject>;
		struct Sprite
		{
			Node node;
			unsigned id{ 999 };
		};
		struct Aura
		{
			std::uint32_t target{};  // form id of the actor this aura follows (0: free)
			Sprite spiral, sparks, heart;
		};

		std::array<RE::NiPointer<RE::NiNode>, 184> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 1> cues{};
		Sprite palm, bridge, tip;
		std::array<Aura, 5> auras;  // five allies at most (Shared Renewal)
		RE::BSSoundHandle wind;

		static void Drop(Sprite& s)
		{
			if (s.node && s.node->parent) {
				s.node->parent->DetachChild(s.node.get());
			}
			s.node.reset();
			s.id = 999;
		}

		bool Place(Sprite& s, unsigned id, Point at, float size, const RE::NiMatrix3& axes)
		{
			if (!parent || id >= library.size() || !library[id]) {
				return false;
			}
			if (s.id != id || !s.node || s.node->parent != parent.get()) {
				Drop(s);
				auto* source = library[id].get();
				s.node.reset(static_cast<RE::NiAVObject*>(source->Clone()));
				if (!s.node || s.node.get() == source) {
					s.node.reset();
					return false;
				}
				parent->AttachChild(s.node.get());
				if (s.node->parent != parent.get()) {
					s.node.reset();
					return false;
				}
				s.id = id;
			}
			RE::NiTransform t;
			t.translate = at;
			t.rotate = axes;
			t.scale = size;
			s.node->local = parent->world.Invert() * t;
			RE::NiUpdateData data{};
			data.time = static_cast<float>(RE::BSTimer::GetSingleton()->smoothedRunTimeMS) * .001f;
			s.node->Update(data);
			return true;
		}

		static bool Play(RE::BSResource::ID& cue, Point p, RE::BSSoundHandle& sound)
		{
			auto* mgr = RE::BSAudioManager::GetSingleton();
			if (!mgr) {
				return false;
			}
			mgr->GetSoundHandleByFile(sound, cue, 0x1A, 64);
			if (!sound.IsValid()) {
				return false;
			}
			sound.SetPosition(p);
			return sound.Play();
		}

		static float Ramp(float t)
		{
			t = std::clamp(t, 0.f, 1.f);
			return t * t * (3 - 2 * t);
		}

		void ClearAura(Aura& a)
		{
			Drop(a.spiral);
			Drop(a.sparks);
			Drop(a.heart);
			a.target = 0;
		}

		Aura* AuraOf(std::uint32_t a_target, bool a_create)
		{
			for (auto& a : auras) {
				if (a.target == a_target) {
					return &a;
				}
			}
			if (a_create) {
				for (auto& a : auras) {
					if (!a.target) {
						a.target = a_target;
						return &a;
					}
				}
			}
			return nullptr;
		}

	public:
		bool Load()
		{
			for (unsigned i = 0; i < library.size(); ++i) {
				const auto path = fmt::format(R"(Lifewarden\Renewal01\Renew{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Missing FX {}", path);
					return false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Renewal01\Cue{}.wav)", i);
				if (!LFW::Core::GameHasFile(file)) {
					SKSE::log::error("Missing sound {}", file);
					return false;
				}
				cues[i].GenerateFromPath(file.c_str());
			}
			return true;
		}

		// The sprites hang from the parent of the player's 3D root. When that parent
		// changes (a new cell, a load) every sprite is gone with the old one.
		bool Bind(RE::PlayerCharacter* p)
		{
			auto* root = p->Get3D(false);
			if (!root || !root->parent) {
				return false;
			}
			if (parent.get() != root->parent) {
				ClearHands(true);
				for (auto& a : auras) {
					const auto target = a.target;
					Drop(a.spiral);
					Drop(a.sparks);
					Drop(a.heart);
					a.target = target;  // the effect goes on: only its art is rebuilt
				}
				parent.reset(root->parent);
			}
			return true;
		}

		void Silence()
		{
			if (wind.IsValid() && wind.IsPlaying()) {
				wind.FadeOutAndRelease(95);
			}
			wind = RE::BSSoundHandle{};
		}

		void Sound(Point p)
		{
			Silence();
			if (!Play(cues[0], p, wind)) {
				SKSE::log::warn("Renewal sound unavailable");
			}
		}

		// The art of a cast that a new one cut: its sprites keep where they were and shrink (a_k is the ratio to the last frame).
		static void Shrink(Sprite& s, float a_k)
		{
			if (s.node) {
				s.node->local.scale *= a_k;
			}
		}

		using Leftovers = std::vector<RE::NiPointer<RE::NiAVObject>>;
		static void Take(Sprite& s, Leftovers& o)
		{
			if (s.node) {
				o.push_back(std::move(s.node));
			}
			s.node.reset();
			s.id = 999;
		}

		// The nodes of a cast that a new one cut go to o, still attached; the sound fades and the object is empty again.
		void Surrender(Leftovers& o, bool a_silence)
		{
			Take(palm,o);Take(bridge,o);Take(tip,o);
			ClearHands(a_silence);
		}

		void FadeHands(float a_k)
		{
			Shrink(palm, a_k);
			Shrink(bridge, a_k);
			Shrink(tip, a_k);
		}

		void ClearHands(bool a_silence)
		{
			Drop(palm);
			Drop(bridge);
			Drop(tip);
			if (a_silence) {
				Silence();
			}
		}

		// Hand light, from t seconds into the gesture.
		void Charge(float t, Point l, Point r, float scale)
		{
			const float b = .79f * Ramp((t - .10f) / .35f) * (1 - Ramp((t - .88f) / .22f));
			if (b < .015f) {
				ClearHands(false);
				return;
			}
			const Point pos = r + Point{ 0, 0, scale * (7.1f + 2 * Ramp((t - .52f) / .37f)) };
			Place(palm, static_cast<unsigned>(t * 24) % 24, pos, scale * std::sqrt(b), RE::NiMatrix3{});
			const float join = b * Ramp((t - .24f) / .22f) * (1 - Ramp((t - .64f) / .21f));
			auto z = l - pos;
			const float len = z.Unitize();
			if (join < .022f || len < 1.2f || len > 54.f) {
				Drop(bridge);
				Drop(tip);
				return;
			}
			auto y = z.Cross(Point{ 0, 0, 1 });
			if (y.Unitize() < .01f) {
				y = z.Cross(Point{ 1, 0, 0 });
				y.Unitize();
			}
			Place(bridge, 24 + std::min(9u, static_cast<unsigned>(join * 12)), (pos + l) * .5f, len,
				RE::NiMatrix3(y.Cross(z), y, z).Transpose());
			Place(tip, 168 + static_cast<unsigned>(15 * join), l, .34f * scale, RE::NiMatrix3{});
		}

		// The aura of one target, from the age of its effect (the engine's own elapsed time).
		void Impact(std::uint32_t a_target, Point p, Point chest, float age, float scale)
		{
			auto* a = AuraOf(a_target, true);
			if (!a) {
				return;
			}
			const unsigned slot = static_cast<unsigned>(a - auras.data());
			const float angle = slot * 1.36f;
			const RE::NiMatrix3 m({ std::cos(angle), std::sin(angle), 0 }, { -std::sin(angle), std::cos(angle), 0 }, { 0, 0, 1 });
			if (age < 38.f / 24) {
				Place(a->spiral, 34 + std::min(37u, static_cast<unsigned>(age * 24)), p, scale, m);
			} else {
				Drop(a->spiral);
			}
			const auto id = age < 10 ? 72 + static_cast<unsigned>(age * 24) % 48 : 120 + std::min(47u, static_cast<unsigned>((age - 10) * 24));
			Place(a->sparks, id, p, scale, m);
			const float life = Ramp((age + .11f) / .32f) * (1 - Ramp((age - 10) / 2));
			const float phase = (age - std::round(age) - .05f) / .168f;
			const float power = (.28f + .49f * std::exp(-phase * phase)) * life + .63f * (1 - Ramp((age - .24f) / 1.02f));
			if (power < .025f) {
				Drop(a->heart);
				return;
			}
			auto eye = RE::PlayerCamera::GetActiveCameraPosition() - chest;
			eye.Unitize();
			Place(a->heart, 168 + std::min(15u, static_cast<unsigned>(15 * power + .5f)),
				chest + (eye * 12.f + Point{ 0, 0, 1 }) * scale, scale, RE::NiMatrix3{});
		}

		// The target has no 3D model (door, travel): the art goes, the slot stays.
		void HideAura(std::uint32_t a_target)
		{
			if (auto* a = AuraOf(a_target, false)) {
				Drop(a->spiral);
				Drop(a->sparks);
				Drop(a->heart);
			}
		}

		void ClearAuraOf(std::uint32_t a_target)
		{
			if (auto* a = AuraOf(a_target, false)) {
				ClearAura(*a);
			}
		}

		// Frees every aura whose target is not in the live list.
		void Keep(const std::vector<std::uint32_t>& a_live)
		{
			for (auto& a : auras) {
				if (a.target && std::find(a_live.begin(), a_live.end(), a.target) == a_live.end()) {
					ClearAura(a);
				}
			}
		}

		void Reset()
		{
			ClearHands(true);
			for (auto& a : auras) {
				ClearAura(a);
			}
			parent.reset();
		}

		static float Brightness(float t)  // the hand light, for the log
		{
			return .79f * Ramp((t - .10f) / .35f) * (1 - Ramp((t - .88f) / .22f));
		}
	};
}
