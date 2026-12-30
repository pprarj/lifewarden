#pragma once

// The visual and sound effects of Mercy of Arkay: 233 baked meshes (the hand light 000-015, the
// seal on the ground 016-031, the spirit and the descent on the ally 032-232) and four sound
// mixes. The hands belong to the gesture; the art on the ally belongs to the pulse and goes on
// after the gesture is over. The formulas are the ones of the preview the art was signed with.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace LFW::Touch
{
	class MercyFX
	{
		using Point = RE::NiPoint3;
		using Node = RE::NiPointer<RE::NiAVObject>;
		struct Sprite
		{
			Node node;
			unsigned id{ 999 };
		};

		std::array<RE::NiPointer<RE::NiNode>, 233> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 4> cues{};
		Sprite palm[2], globe, seal;
		RE::BSSoundHandle sounds[4];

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

		static float Ease(float v)
		{
			v = std::clamp(v, 0.f, 1.f);
			return v * v * (3.f - 2.f * v);
		}

		static RE::NiMatrix3 Face(float angle)
		{
			Point d{ std::sin(angle), std::cos(angle), 0 };
			return RE::NiMatrix3({ d.y, -d.x, 0 }, d, { 0, 0, 1 }).Transpose();
		}

		void StopSound(unsigned i)
		{
			auto& s = sounds[i];
			if (s.IsValid() && s.IsPlaying()) {
				s.FadeOutAndRelease(75);
			}
			s = RE::BSSoundHandle{};
		}

	public:
		// The frame of the spirit on the ally, from the age measured at the cure (-1: none).
		static int Image(float a_age)
		{
			if (a_age < -2.7f || a_age >= 4.60f) {
				return -1;
			}
			return a_age < 2.8f ? 32 + std::clamp(static_cast<int>((a_age + 2.7f) * 30.f), 0, 164) :
			                      197 + std::clamp(static_cast<int>((a_age - 2.8f) * 20.f), 0, 35);
		}

		// The strength of the hand light: t seconds into the gesture, a_age seconds from the cure.
		static float Power(float t, float a_age)
		{
			return Ease((t - .21f) / .73f) * (.41f + .53f * Ease((t - 1.27f) / .87f) + .35f * Ease((t - 2.49f) / .4f)) *
			       (1 - Ease(a_age / .32f));
		}

		bool Load()
		{
			for (unsigned i = 0; i < library.size(); ++i) {
				const auto path = fmt::format(R"(Lifewarden\Arkay01\Arkay{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Missing FX {}", path);
					return false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Arkay01\Cue{}.wav)", i);
				if (!LFW::Core::GameHasFile(file)) {
					SKSE::log::error("Missing sound {}", file);
					return false;
				}
				cues[i].GenerateFromPath(file.c_str());
			}
			return true;
		}

		// The sprites hang from the parent of the player's 3D root; when it changes every sprite goes.
		bool Bind(RE::PlayerCharacter* p)
		{
			auto* root = p->Get3D(false);
			if (!root || !root->parent) {
				return false;
			}
			if (parent.get() != root->parent) {
				ClearHands();
				Drop(globe);
				Drop(seal);
				parent.reset(root->parent);
			}
			return true;
		}

		void Sound(unsigned i, Point pos)
		{
			StopSound(i);
			if (!Play(cues[i], pos, sounds[i])) {
				SKSE::log::warn("Mercy cue {} unavailable", i);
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
			Take(palm[0],o);Take(palm[1],o);
			ClearHands();if(a_silence)SilenceChant();
		}

		void FadeHands(float a_k)
		{
			Shrink(palm[0], a_k);
			Shrink(palm[1], a_k);
		}

		void ClearHands() { Drop(palm[0]); Drop(palm[1]); }

		// The chant of the caster (cue 0 or 1) is cut when the gesture dies before its pulse.
		void SilenceChant()
		{
			StopSound(0);
			StopSound(1);
		}

		// Hand light, t seconds into the gesture, a_age seconds from the pulse.
		void Charge(float t, float a_age, Point l, Point r, float size)
		{
			const float power = Power(t, a_age);
			if (power < .018f) {
				ClearHands();
				return;
			}
			for (unsigned i = 0; i < 2; ++i) {
				Place(palm[i], (static_cast<unsigned>(t * 16) + i * 7) % 16, i ? r : l, size * std::sqrt(power), Face(t * .2f));
			}
		}

		// The spirit and the seal on the ally: feet, yaw and scale of the ally. False when the model is missing.
		bool Show(float a_age, Point feet, float yaw, float size)
		{
			const int frame = Image(a_age);
			if (frame < 0) {
				Drop(globe);
				Drop(seal);
				return true;
			}
			const float f = Ease((a_age + 2.64f) / .81f) * (.11f + .89f * Ease((a_age + .13f) / .34f)) *
			                (1 - Ease((a_age - 1.99f) / 1.61f));
			if (f > .035f) {
				Place(seal, 16 + static_cast<unsigned>(15 * f + .5f), feet + Point{ 0, 0, 2.8f }, size, Face(yaw - a_age * .084f));
			} else {
				Drop(seal);
			}
			return Place(globe, static_cast<unsigned>(frame), feet, size, Face(yaw + 3.52f));
		}

		// The art of the ally only (the target is gone, dead, or has no 3D): the hands stay as they are.
		void ClearAlly()
		{
			Drop(globe);
			Drop(seal);
		}

		void Reset()
		{
			ClearHands();
			ClearAlly();
			for (unsigned i = 0; i < 4; ++i) {
				StopSound(i);
			}
			parent.reset();
		}
	};
}
