#pragma once

// The art of Shadow Embrace: 285 models of threads and arms (Spirit000..284), cloned per use and placed
// between two actors, and the four cues. Nothing here decides anything: a failure only means no art.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

namespace LFW::Touch::Embrace
{
	class FX
	{
	public:
		using Point = RE::NiPoint3;
		using Node = RE::NiPointer<RE::NiAVObject>;
		struct Sprite
		{
			Node node;
			unsigned id{ 999 };
		};

		static constexpr unsigned kModels = 285;
		std::array<RE::NiPointer<RE::NiNode>, kModels> library{};
		RE::NiPointer<RE::NiNode> parent;
		std::array<RE::BSResource::ID, 4> cues{};
		bool loaded{};

		static void Drop(Sprite& a_sprite)
		{
			if (a_sprite.node && a_sprite.node->parent) {
				a_sprite.node->parent->DetachChild(a_sprite.node.get());
			}
			a_sprite.node.reset();
			a_sprite.id = 999;
		}

		bool Place(Sprite& a_sprite, unsigned a_id, Point a_at, float a_size, const RE::NiMatrix3& a_axes)
		{
			if (!parent || a_id >= library.size() || !library[a_id]) {
				return false;
			}
			if (a_sprite.id != a_id || !a_sprite.node || a_sprite.node->parent != parent.get()) {
				Drop(a_sprite);
				auto* source = library[a_id].get();
				a_sprite.node.reset(static_cast<RE::NiAVObject*>(source->Clone()));
				if (!a_sprite.node || a_sprite.node.get() == source) {
					a_sprite.node.reset();
					return false;
				}
				parent->AttachChild(a_sprite.node.get());
				if (a_sprite.node->parent != parent.get()) {
					a_sprite.node.reset();
					return false;
				}
				a_sprite.id = a_id;
			}
			RE::NiTransform t;
			t.translate = a_at;
			t.rotate = a_axes;
			t.scale = a_size;
			a_sprite.node->local = parent->world.Invert() * t;
			RE::NiUpdateData data{};
			data.time = static_cast<float>(RE::BSTimer::GetSingleton()->smoothedRunTimeMS) * .001f;
			a_sprite.node->Update(data);
			return true;
		}

		static bool Play(RE::BSResource::ID& a_cue, Point a_at, RE::BSSoundHandle& a_sound)
		{
			auto* mgr = RE::BSAudioManager::GetSingleton();
			if (!mgr) {
				return false;
			}
			mgr->GetSoundHandleByFile(a_sound, a_cue, 0x1A, 64);
			if (!a_sound.IsValid()) {
				return false;
			}
			a_sound.SetPosition(a_at);
			return a_sound.Play();
		}

		bool Load()
		{
			for (unsigned i = 0; i < library.size(); ++i) {
				const auto path = fmt::format(R"(Lifewarden\Embrace01\Spirit{:03}.nif)", i);
				RE::BSModelDB::Demand(path.c_str(), library[i], RE::BSModelDB::DBTraits::ArgsType{});
				if (!library[i]) {
					SKSE::log::error("Embrace: missing {}", path);
					return loaded = false;
				}
			}
			for (unsigned i = 0; i < cues.size(); ++i) {
				const auto file = fmt::format(R"(Sound\FX\Lifewarden\Embrace01\{}{}.wav)", i < 2 ? "Return" : "Heal", i % 2 ? "Crimson" : "Violet");
				if (!LFW::Core::GameHasFile(file)) {
					SKSE::log::error("Embrace: missing {}", file);
					return loaded = false;
				}
				cues[i].GenerateFromPath(file.c_str());
			}
			return loaded = true;
		}

		void Sound(unsigned a_cue, Point a_at)
		{
			RE::BSSoundHandle handle;
			if (!Play(cues[a_cue], a_at, handle)) {
				SKSE::log::warn("Embrace: could not play cue {}", a_cue);
			}
		}

		// The space the sprites live in: the parent of the player's root. False when it is not there.
		bool Begin(RE::PlayerCharacter* a_player)
		{
			auto* root = a_player->Get3D(false);
			if (!root || !root->parent) {
				return false;
			}
			parent.reset(root->parent);
			return true;
		}

		void Link(Sprite& a_sprite, Point a_from, Point a_to, unsigned a_frame)
		{
			auto z = a_to - a_from;
			const float d = z.Unitize();
			if (d < 8.f) {
				Drop(a_sprite);
				return;
			}
			auto y = z.Cross(Point{ 0, 0, 1 });
			if (y.Unitize() < .01f) {
				y = z.Cross(Point{ 1, 0, 0 });
				y.Unitize();
			}
			auto x = y.Cross(z);
			RE::NiMatrix3 m;
			for (int k = 0; k < 3; ++k) {
				m.entry[k][0] = x[k];
				m.entry[k][1] = y[k];
				m.entry[k][2] = z[k];
			}
			Place(a_sprite, a_frame, (a_from + a_to) * .5f, d / 360.f, m);
		}
	};
}
