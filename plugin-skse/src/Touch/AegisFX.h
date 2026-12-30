#pragma once

// The visual and sound effects of the Aegis of Stendarr: 166 baked meshes (hand light
// 000-015, the chalice 016-031, the beam and its tip 032-047 and 150-165, the barrier
// forming 048-071 and standing 072-079, the rune band 080-087, two degrees of cracks
// 088-089, the shock of a blow 090-111, the shattering 112-149) and four sound cues
// (0 the invocation, 1 a blow, 2 a blow on a weak shield, 3 the break). The hands belong
// to the gesture; the barrier belongs to the effect on the target and goes on after the
// gesture is over. This class draws what it is told and counts nothing of its own.
#include "Core/GameFile.h"
#include "Touch/Timeline.h"

#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace LFW::Touch
{
	class AegisFX
	{
		using Point = RE::NiPoint3;
		using Node = RE::NiPointer<RE::NiAVObject>;
		struct Sprite
		{
			Node node;
			unsigned id{ 999 };
		};

		std::array<RE::NiPointer<RE::NiNode>, 166> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 4> cues{};
		Sprite palm[2], sign, beam, light;          // the gesture
		// The barrier: one set of sprites per shield on screen (two with Twin Aegis). The mesh library is shared.
		static constexpr unsigned kWards = 2;
		struct WardArt
		{
			Sprite globe, runes, crack, shock, seal;
		} wards[kWards];
		RE::BSSoundHandle sounds[4];
		bool launched{};
		Point beamOrigin{};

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

		// Faces the viewer (or the given direction) around the vertical axis.
		static RE::NiMatrix3 Face(Point d)
		{
			d.z = 0;
			if (d.Unitize() < .001f) {
				d = { 0, 1, 0 };
			}
			return RE::NiMatrix3({ d.y, -d.x, 0 }, d, { 0, 0, 1 }).Transpose();
		}

		static unsigned Level(float f, unsigned n = 15) { return static_cast<unsigned>(std::clamp(f, 0.f, 1.f) * n + .5f); }

		void StopSound(unsigned i)
		{
			auto& s = sounds[i];
			if (s.IsValid() && s.IsPlaying()) {
				s.FadeOutAndRelease(75);
			}
			s = RE::BSSoundHandle{};
		}

	public:
		bool Load()
		{
			for (unsigned i = 0; i < library.size(); ++i) {
				const auto path = fmt::format(R"(Lifewarden\Aegis01\Aegis{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Missing FX {}", path);
					return false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Aegis01\Cue{}.wav)", i);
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
				ClearWard();
				parent.reset(root->parent);
			}
			return true;
		}

		void Sound(unsigned i, Point at)
		{
			StopSound(i);
			if (!Play(cues[i], at, sounds[i])) {
				SKSE::log::warn("Aegis cue {} unavailable", i);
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
			Take(palm[0],o);Take(palm[1],o);Take(sign,o);Take(beam,o);Take(light,o);
			ClearHands(a_silence);
		}

		void FadeHands(float a_k)
		{
			Shrink(palm[0], a_k);
			Shrink(palm[1], a_k);
			Shrink(sign, a_k);
			Shrink(beam, a_k);
			Shrink(light, a_k);
		}

		void ClearHands(bool a_silence)
		{
			Drop(palm[0]);
			Drop(palm[1]);
			Drop(sign);
			Drop(beam);
			Drop(light);
			launched = false;
			if (a_silence) {
				StopSound(0);
			}
		}

		// Hands, chalice and beam, from t seconds into the gesture; dst is where the beam goes.
		void Charge(float t, Point l, Point r, Point dst, float scale)
		{
			const float power = Ease((t - .42f) / .71f) * (1 - Ease((t - 1.74f) / .45f));
			const Point up{ 0, 0, 1 };
			const auto center = (l + r) * .5f + up * (7.f * scale);
			const auto rot = Face(RE::PlayerCamera::GetActiveCameraPosition() - center);
			for (unsigned i = 0; i < 2; ++i) {
				if (power < .02f) {
					Drop(palm[i]);
				} else {
					Place(palm[i], (static_cast<unsigned>(t * 19) + i * 7) % 16, i ? r : l, scale * std::sqrt(power), rot);
				}
			}
			const float a = power * Ease((t - .75f) / .29f) * (1 - Ease((t - 1.45f) / .28f));
			if (a > .03f) {
				Place(sign, 16 + Level(a), center, scale * (.76f + .25f * a), rot);
			} else {
				Drop(sign);
			}
			if (t > 1.65f && t < 2.38f) {
				if (t < 1.71f || !launched) {
					beamOrigin = r;
					launched = true;
				}
				const float q = Ease((t - 1.65f) / .44f);
				const auto p = beamOrigin + (dst - beamOrigin) * q + up * (17 * scale * std::sin(q * 3.141593f));
				const float k = 1 - Ease((t - 2.02f) / .35f);
				auto z = p - beamOrigin;
				const float len = z.Unitize();
				auto y = z.Cross(up);
				if (y.Unitize() < .01f) {
					y = z.Cross(Point{ 1, 0, 0 });
					y.Unitize();
				}
				if (len > 2 && k > .025f) {
					Place(beam, 32 + Level(k), (p + beamOrigin) * .5f, len, RE::NiMatrix3(y.Cross(z), y, z).Transpose());
				} else {
					Drop(beam);
				}
				if (k > .025f) {
					Place(light, 150 + Level(k), p, scale, rot);
				} else {
					Drop(light);
				}
			} else {
				launched = false;
				Drop(beam);
				Drop(light);
			}
		}

		// The barrier on its target. age: the engine's own elapsed time of the effect;
		// since: seconds since the last blow; left100: what is left of the shield on a
		// scale of 100; direction: where the last blow came from; fade: 1, or the
		// smooth exit of the last 0.85 s.
		void Show(unsigned slot, Point center, float scale, float age, float since, float left100, Point direction, float fade)
		{
			auto& w = wards[std::min(slot, kWards - 1)];
			auto eye = RE::PlayerCamera::GetActiveCameraPosition() - center;
			const auto view = Face(eye);
			const auto side = Face(direction);
			if (left100 <= 0) {
				Drop(w.seal);
				Drop(w.crack);
				Drop(w.runes);
				if (since < 38.f / 30) {
					Place(w.globe, 112 + std::min(37u, static_cast<unsigned>(since * 30)), center, scale, side);
				} else {
					Drop(w.globe);
				}
			} else {
				const float k = fade * (.92f + .08f * std::sin(age * 2.7f));
				if (fade < .059f) {
					ClearWard(slot);
					return;
				}
				const auto id = age < .65f ? 48 + std::min(23u, static_cast<unsigned>(age * 24 / .65f)) : 72 + Level(k, 7);
				Place(w.globe, id, center, scale, view);
				const float band = fade * Ease((age - .24f) / .25f);
				if (band > .04f) {
					Place(w.runes, 80 + Level(band, 7), center, scale, Face({ std::sin(age * .137f), std::cos(age * .137f), 0 }));
				} else {
					Drop(w.runes);
				}
				const float f = Ease((age - .27f) / .31f) * (1 - Ease((age - .73f) / .64f));
				if (f > .035f) {
					eye.Unitize();
					Place(w.seal, 16 + Level(f), center + (Point{ 0, 0, 6 } + eye * 63.f) * scale, scale * 2.f, view);
				} else {
					Drop(w.seal);
				}
				if (left100 < 99.99f && fade > .35f) {
					Place(w.crack, left100 <= 45 ? 89 : 88, center, scale, side);
				} else {
					Drop(w.crack);
				}
			}
			if (since < 22.f / 28) {
				Place(w.shock, 90 + std::min(21u, static_cast<unsigned>(since * 28)), center, scale, side);
			} else {
				Drop(w.shock);
			}
		}

		// The target has no 3D model (door, travel): the art goes, the effect stays.
		void ClearWard(unsigned slot)
		{
			auto& w = wards[std::min(slot, kWards - 1)];
			Drop(w.globe);
			Drop(w.runes);
			Drop(w.crack);
			Drop(w.shock);
			Drop(w.seal);
		}

		void ClearWard()
		{
			for (unsigned i = 0; i < kWards; ++i) {
				ClearWard(i);
			}
		}

		// The sound of the blows and of the break plays on after the art is gone.
		void Reset()
		{
			ClearHands(true);
			ClearWard();
			for (unsigned i = 1; i < 4; ++i) {
				StopSound(i);
			}
			parent.reset();
		}
	};
}
