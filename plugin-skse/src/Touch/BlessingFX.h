#pragma once

// The visual and sound effects of Mara's Blessing: 195 baked meshes and two sound cues (female and male).
// Frames: 000-061 the light that prepares (016-031 the flower of the floor, 032-061 the dust), 062-102 the
// column on each ally, 103-118 the glow on the chest, 119-134 the link between the hands and the trails,
// 135-150 the contour of the circle, 151-194 the wave and the flower on the floor. The hands belong to the
// gesture; the circle and the columns belong to the cast and go on after it.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

#include "Touch/Blessing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace LFW::Touch
{
	class BlessingFX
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
			Sprite burst, core;
		};

		std::array<RE::NiPointer<RE::NiNode>, 195> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 2> cues{};
		std::array<Sprite, 2> hands;
		std::array<std::array<Sprite, 4>, 2> trails;
		std::array<std::array<Point, 4>, 2> last{};
		float sampledAt{ -1.f };
		Sprite flower, dust, threads, rim, wave;
		std::vector<Aura> auras;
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

		void Silence()
		{
			if (wind.IsValid() && wind.IsPlaying()) {
				wind.FadeOutAndRelease(70);
			}
			wind = RE::BSSoundHandle{};
		}

	public:
		bool Load()
		{
			for (unsigned i = 0; i < library.size(); ++i) {
				const auto path = fmt::format(R"(Lifewarden\Blessing01\Bless{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Missing FX {}", path);
					return false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Blessing01\Cue{}.wav)", i);
				if (!LFW::Core::GameHasFile(file)) {
					SKSE::log::error("Missing sound {}", file);
					return false;
				}
				cues[i].GenerateFromPath(file.c_str());
			}
			return true;
		}

		// The sprites hang from the parent of the player's 3D root. When that parent changes (a new
		// cell, a load) every sprite is gone with the old one.
		bool Bind(RE::PlayerCharacter* p)
		{
			auto* root = p->Get3D(false);
			if (!root || !root->parent) {
				return false;
			}
			if (parent.get() != root->parent) {
				ClearAll(true);
				parent.reset(root->parent);
			}
			return true;
		}

		// Cue 0 for a woman, 1 for a man: 5.22 s, longer than the gesture; it is faded only when the cast is cut.
		void Sound(unsigned i, Point p)
		{
			Silence();
			if (i >= cues.size() || !Play(cues[i], p, wind)) {
				SKSE::log::warn("Blessing cue {} unavailable", i);
			}
		}

		// The light of the gesture. t is the clock of the gesture, power the charge (0 drops everything),
		// feet the center of the circle, l and r the hands.
		void Charge(float t, float power, Point feet, float scale, Point l, Point r)
		{
			if (power < .025f) {
				ClearHands(false);
				return;
			}
			const float level = std::min(1.f, power / 1.29f);
			const float theta = .28f * t;
			const RE::NiMatrix3 m({ cosf(theta), sinf(theta), 0 }, { -sinf(theta), cosf(theta), 0 }, { 0, 0, 1 });
			Place(flower, 16 + static_cast<unsigned>(15 * level + .5f), feet, scale * (.84f + .16f * Blessing::Ease((t - .5f) / 1.8f)), m);
			Place(dust, 32 + static_cast<unsigned>(t * 16.8f) % 30, feet, scale * std::min(1.f, 2.5f * power), m);
			for (unsigned i = 0; i < 2; ++i) {
				const auto p = i ? r : l;
				Place(hands[i], (static_cast<unsigned>(t * 16.f) + 7 * i) % 16, p, scale * sqrtf(power), m);
				auto& hist = last[i];
				if (sampledAt < 0) {
					hist.fill(p);
				} else if (t - sampledAt >= .039f) {
					for (int k = 3; k > 0; --k) {
						hist[k] = hist[k - 1];
					}
					hist[0] = p;
				}
				auto at = p;
				for (unsigned k = 0; k < 4; ++k) {
					auto dir = hist[k] - at;
					const float len = dir.Unitize();
					auto& s = trails[i][k];
					if (len < .8f || len > 36.f) {
						Drop(s);
					} else {
						auto y = dir.Cross(Point{ 0, 0, 1 });
						if (y.Unitize() < .01f) {
							y = dir.Cross(Point{ 1, 0, 0 });
							y.Unitize();
						}
						Place(s, 127 + 2 * k + i, (at + hist[k]) * .5f, len, RE::NiMatrix3(y.Cross(dir), y, dir).Transpose());
					}
					at = hist[k];
				}
			}
			if (t - sampledAt >= .039f) {
				sampledAt = t;
			}
			const float b = power * Blessing::Ease((t - 1.67f) / .45f) * (1 - Blessing::Ease((t - 2.47f) / .32f));
			Point dir = r - l;
			const float len = dir.Unitize();
			if (b > .04f && len > 1.f && len < 135.f) {
				auto y = dir.Cross(Point{ 0, 0, 1 });
				if (y.Unitize() < .01f) {
					y = dir.Cross(Point{ 1, 0, 0 });
					y.Unitize();
				}
				Place(threads, 119 + std::min(7u, static_cast<unsigned>(7 * b)), (l + r) * .5f, len,
					RE::NiMatrix3(y.Cross(dir), y, dir).Transpose());
			} else {
				Drop(threads);
			}
		}

		// The contour and the wave on the floor at the center of the circle; t is the clock of the cast, age
		// the time since the cure instant.
		void Circle(Point o, float t, float age)
		{
			const auto r = Blessing::Rim(t, age);
			const auto w = Blessing::Wave(age);
			if (r < 0) {
				Drop(rim);
			} else {
				Place(rim, static_cast<unsigned>(r), o, 1.f, RE::NiMatrix3{});
			}
			if (w < 0) {
				Drop(wave);
			} else {
				Place(wave, static_cast<unsigned>(w), o, 1.f, RE::NiMatrix3{});
			}
		}

		void ClearAura(std::size_t i)
		{
			if (i < auras.size()) {
				Drop(auras[i].burst);
				Drop(auras[i].core);
			}
		}

		// The column and the glow on ally i, a_age seconds after they received the cure.
		void Impact(std::size_t i, Point feet, Point chest, float age, float scale, bool self)
		{
			const auto id = Blessing::Pillar(age);
			if (id < 0) {
				ClearAura(i);
				return;
			}
			if (i >= auras.size()) {
				auras.resize(i + 1);
			}
			auto& s = auras[i];
			const float angle = static_cast<float>(i) * 1.36f;
			const RE::NiMatrix3 m({ cosf(angle), sinf(angle), 0 }, { -sinf(angle), cosf(angle), 0 }, { 0, 0, 1 });
			Place(s.burst, static_cast<unsigned>(id), feet, scale * (self ? .91f : 1.f), m);
			float power = Blessing::Ease((age + .012f) / .117f) * expf(-std::max(0.f, age - .17f) * 1.92f) *
			              (1 - Blessing::Ease((age - 1.27f) / .7f));
			if (self) {
				power *= .54f;
			}
			if (power < .025f) {
				Drop(s.core);
			} else {
				auto eye = RE::PlayerCamera::GetActiveCameraPosition() - chest;
				eye.Unitize();
				Place(s.core, 103 + static_cast<unsigned>(15 * power + .5f), chest + (eye * 13.f + Point{ 0, 0, 5 }) * scale, scale,
					RE::NiMatrix3{});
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
			for(auto& s:hands)Take(s,o);for(auto& a:trails)for(auto& s:a)Take(s,o);Take(flower,o);Take(dust,o);Take(threads,o);
			ClearHands(a_silence);
		}

		void FadeHands(float a_k)
		{
			for (auto& s : hands) {
				Shrink(s, a_k);
			}
			for (auto& a : trails) {
				for (auto& s : a) {
					Shrink(s, a_k);
				}
			}
			Shrink(flower, a_k);
			Shrink(dust, a_k);
			Shrink(threads, a_k);
		}

		void ClearHands(bool a_silence)
		{
			sampledAt = -1;
			for (auto& s : hands) {
				Drop(s);
			}
			for (auto& a : trails) {
				for (auto& s : a) {
					Drop(s);
				}
			}
			Drop(flower);
			Drop(dust);
			Drop(threads);
			if (a_silence) {
				Silence();
			}
		}

		// The circle, the columns and the glow: what the cast owns after the gesture is over.
		void ClearArt()
		{
			Drop(rim);
			Drop(wave);
			for (std::size_t i = 0; i < auras.size(); ++i) {
				ClearAura(i);
			}
			auras.clear();
		}

		void ClearAll(bool a_silence)
		{
			ClearHands(a_silence);
			ClearArt();
		}
	};
}
