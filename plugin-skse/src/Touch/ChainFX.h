#pragma once

// The visual and sound effects of Kynareth's Thread: 121 baked meshes (the arc 001-045, the
// impact 046-100, the hand light 101-120) and six sound cues. The hands belong to the gesture;
// the arcs and the impacts belong to the chain and go on after the gesture is over.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace LFW::Touch
{
	class ChainFX
	{
		using Point = RE::NiPoint3;
		using Node = RE::NiPointer<RE::NiAVObject>;
		struct Sprite
		{
			Node node;
			unsigned id{ 999 };
		};

		std::array<RE::NiPointer<RE::NiNode>, 121> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 6> cues{};
		std::array<Sprite, 2> hands;
		std::array<Sprite, 4> flows, hits;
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
				const auto path = fmt::format(R"(Lifewarden\Chain01\Heal{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Missing FX {}", path);
					return false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Chain01\Cue{}.wav)", i);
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

		// Cue 0 (the wind of the gesture) is kept to be faded; the others play once.
		void Sound(unsigned i, Point p)
		{
			RE::BSSoundHandle h;
			if (i == 0) {
				Silence();
			}
			if (i >= cues.size() || !Play(cues[i], p, i == 0 ? wind : h)) {
				SKSE::log::warn("Chain cue {} unavailable", i);
			}
		}

		// Hand light, from t seconds into the gesture; a size under 0.01 drops it.
		void Charge(float t, Point left, Point right, float size)
		{
			const unsigned frame = 101 + static_cast<unsigned>(t * 30) % 20;
			for (unsigned i = 0; i < 2; i++) {
				if (size < .01f) {
					Drop(hands[i]);
				} else {
					Place(hands[i], frame, i ? right : left, size, RE::NiMatrix3{});
				}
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
			for(auto& s:hands)Take(s,o);
			ClearHands(a_silence);
		}

		void FadeHands(float a_k)
		{
			for (auto& s : hands) {
				Shrink(s, a_k);
			}
		}

		void ClearHands(bool a_silence)
		{
			for (auto& s : hands) {
				Drop(s);
			}
			if (a_silence) {
				Silence();
			}
		}

		// The impact i on a target, a_age seconds after it.
		void Impact(unsigned i, Point p, float age, float scale)
		{
			if (i >= hits.size()) {
				return;
			}
			if (age < 0 || age >= 2.2f) {
				Drop(hits[i]);
				return;
			}
			Place(hits[i], 46 + std::min(54u, static_cast<unsigned>(age * 25)), p, scale, RE::NiMatrix3{});
		}

		// The arc i from p to q; a_fraction counts the flight (1 at the impact). a_returning is the
		// alternate orientation of the first arc that comes back to the caster after a directed cast.
		void Flow(unsigned i, Point p, Point q, float fraction, bool returning)
		{
			if (i >= flows.size()) {
				return;
			}
			auto z = q - p;
			const float d = z.Unitize();
			if (fraction < 0 || fraction >= 1.875f || d < 3.f) {
				Drop(flows[i]);
				return;
			}
			auto y = z.Cross(Point{ 0, 0, 1 });
			if (y.Unitize() < .01f) {
				y = z.Cross(Point{ 1, 0, 0 });
				y.Unitize();
			}
			auto x = y.Cross(z);
			if (returning) {
				x = x * .32f + y * .94741754f;
				y = z.Cross(x);
			}
			RE::NiMatrix3 m;
			for (int k = 0; k < 3; ++k) {
				m.entry[k][0] = x[k];
				m.entry[k][1] = y[k];
				m.entry[k][2] = z[k];
			}
			Place(flows[i], 1 + std::min(44u, static_cast<unsigned>(fraction * 24)), (p + q) * .5f, d, m);
		}

		void ClearChain()
		{
			for (auto& s : flows) {
				Drop(s);
			}
			for (auto& s : hits) {
				Drop(s);
			}
		}

		void ClearAll(bool a_silence)
		{
			ClearHands(a_silence);
			ClearChain();
		}
	};
}
