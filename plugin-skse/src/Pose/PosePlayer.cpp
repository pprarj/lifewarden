#include "Pose/PosePlayer.h"

#include "Pose/ActiveRoot.h"
#include "Pose/OutputBlock.h"

#include <cstring>
#include <memory>
#include <utility>

namespace LFW::Pose
{
	namespace
	{
		using Fn = void (*)(RE::hkbGenerator*, const RE::hkbContext&, const RE::hkbGeneratorOutput**, RE::hkbGeneratorOutput&, float);
		struct Hook
		{
			std::uintptr_t table{};
			Fn previous{};
		};
		struct Clock
		{
			float time{}, weight{};
		};
		// Published once per concrete generator class; never move or erase an entry.
		std::array<Hook, 16> hooks;
		std::atomic_size_t hookCount{};

		struct Session
		{
			RE::hkbBehaviorGraph* behavior{};
			RE::hkbCharacter* character{};
			RE::hkbGenerator* root{};
			std::array<int, kBones> mapping{};
			const GestureDef* def{};
			Bank banks[2]{};
			std::atomic_int bankIndex{};
			bool female{};
			RE::NiAVObject* viewRoot{};
			std::atomic<Clock> clock{ Clock{} };
			std::atomic_uint calls{}, ownerCalls{}, rootCalls{}, writes{}, failures{};
			std::atomic_int result{}, outputBytes{}, trackCount{}, poseCount{}, poseFlags{};
			// The legs held where the graph had them when the hold began (written on the Havok thread only).
			std::atomic<float> legWeight{ 0.f };
			std::array<Transform, kBones> legSnapshot{};
			bool legsCaptured{};
			// The last pose written (Havok thread only) and, for a session that took over from another, the old one.
			std::array<Transform, kBones> lastFinal{};
			bool lastValid{};
			std::shared_ptr<Session> prev;
			const GestureDef* oldDef{};
			std::array<Transform, kBones> from{};
			bool fromValid{};
			std::atomic<float> mix{ 1.f };
		};
		std::atomic<std::shared_ptr<Session>> current;
		RE::BSTSmartPointer<RE::BShkbAnimationGraph> graphLease;
		std::uint8_t originalFootIK{};
		bool footOwned{}, installed{};

		bool Descendant(RE::NiAVObject* a_node, RE::NiAVObject* a_root)
		{
			for (unsigned depth = 0; a_node && depth < 64; ++depth, a_node = a_node->parent) {
				if (a_node == a_root) {
					return true;
				}
			}
			return false;
		}

		void Apply(RE::hkbGenerator* a_generator, const RE::hkbContext& a_context, RE::hkbGeneratorOutput& a_output)
		{
			const auto session = current.load(std::memory_order_acquire);
			if (!session) {
				return;
			}
			session->calls.fetch_add(1, std::memory_order_relaxed);
			// A context can carry an execution wrapper for the same per-actor behavior.
			if (!a_context.character ||
				(a_context.character != session->character && a_context.character->behaviorGraph.get() != session->behavior)) {
				return;
			}
			session->ownerCalls.fetch_add(1, std::memory_order_relaxed);
			if (a_generator != session->root) {
				return;
			}
			session->rootCalls.fetch_add(1, std::memory_order_relaxed);
			// Write only the selected player's root result, after child blending and
			// chaining. No actor or NiNode mutation is performed on this Havok thread.
			std::byte* block{};
			std::memcpy(&block, &a_output, sizeof(block));
			if (!block) {
				session->result.store(static_cast<int>(WriteResult::nullData));
				session->failures.fetch_add(1);
				return;
			}
			const auto* master = reinterpret_cast<const Master*>(block);
			session->outputBytes.store(master->bytes);
			session->trackCount.store(master->count);
			if (master->bytes < 16 || master->bytes > 1024 * 1024) {
				session->result.store(static_cast<int>(WriteResult::badMaster));
				session->failures.fetch_add(1);
				return;
			}
			if (master->count >= 3 && master->count <= 64 && 16 + master->count * 16 <= master->bytes) {
				const auto* tracks = reinterpret_cast<const Track*>(block + 16);
				session->poseCount.store(tracks[2].count);
				session->poseFlags.store(tracks[2].flags);
			}
			if (session->prev) {
				// First frame of a retargeted session: the pose the old one left is the start of the mix.
				if (session->prev->lastValid) {
					session->from = session->prev->lastFinal;
					session->fromValid = true;
				}
				session->legSnapshot = session->prev->legSnapshot;
				session->legsCaptured = session->prev->legsCaptured;
				session->prev.reset();
			}
			const auto clock = session->clock.load();
			std::array<Transform, kBones> sampled;
			Sample(session->banks[session->bankIndex.load(std::memory_order_acquire)], session->female, clock.time, sampled);
			const auto result = Write({ block, static_cast<std::size_t>(master->bytes) }, session->mapping, sampled,
				*session->def, clock.weight);
			session->result.store(static_cast<int>(result));
			if (const float legs = session->legWeight.load(std::memory_order_acquire); legs > 0 || session->legsCaptured) {
				BoneMask mask = kLegBones;
				for (std::size_t i = 0; i < kBones; ++i) {
					mask[i] = mask[i] && !session->def->rotate[i];
				}
				if (HoldBones({ block, static_cast<std::size_t>(master->bytes) }, session->mapping, mask, session->legSnapshot,
						session->legsCaptured, legs) != WriteResult::ok) {
					session->failures.fetch_add(1);
				}
			}
			if (result == WriteResult::ok) {
				const std::span<std::byte> memory{ block, static_cast<std::size_t>(master->bytes) };
				if (session->fromValid) {
					const float mix = session->mix.load(std::memory_order_acquire);
					if (mix >= 1.f) {
						session->fromValid = false;
					} else {
						std::array<Transform, kBones> now;
						if (ReadPose(memory, session->mapping, now)) {
							BoneMask both{};
							for (std::size_t i = 0; i < kBones; ++i) {
								both[i] = session->def->rotate[i] || session->oldDef->rotate[i];
							}
							ChainBlend(now, session->from, session->oldDef->rotate, session->oldDef->translateBone, session->def->rotate,
								session->def->translateBone, mix);
							StorePose(memory, session->mapping, now, both);
						}
					}
				}
				session->lastValid = ReadPose(memory, session->mapping, session->lastFinal);
				session->writes.fetch_add(1, std::memory_order_release);
			} else {
				session->failures.fetch_add(1);
			}
		}

		template <std::size_t Index>
		void Generate(RE::hkbGenerator* a_generator, const RE::hkbContext& a_context, const RE::hkbGeneratorOutput** a_children,
			RE::hkbGeneratorOutput& a_output, float a_offset)
		{
			// The release publication precedes the vtable swap; each thunk owns its chain.
			(void)hookCount.load(std::memory_order_acquire);
			hooks[Index].previous(a_generator, a_context, a_children, a_output, a_offset);
			Apply(a_generator, a_context, a_output);
		}

		template <std::size_t... Index>
		constexpr auto MakeThunks(std::index_sequence<Index...>)
		{
			return std::array<Fn, sizeof...(Index)>{ &Generate<Index>... };
		}
		constexpr auto thunks = MakeThunks(std::make_index_sequence<16>{});

		bool Attach(RE::hkbGenerator* a_generator)
		{
			if (!a_generator) {
				return false;
			}
			const auto table = *reinterpret_cast<const std::uintptr_t*>(a_generator);
			const auto count = hookCount.load(std::memory_order_acquire);
			for (std::size_t i = 0; i < count; ++i) {
				if (hooks[i].table == table) {
					return true;
				}
			}
			if (count == hooks.size()) {
				return false;
			}
			const auto previous = *reinterpret_cast<const Fn*>(table + 0x17 * sizeof(void*));
			if (!previous) {
				return false;
			}
			hooks[count] = { table, previous };
			hookCount.store(count + 1, std::memory_order_release);
			REL::safe_write(table + 0x17 * sizeof(void*), reinterpret_cast<std::uintptr_t>(thunks[count]));
			const auto* type = a_generator->GetClassType();
			SKSE::log::info("Pose | concrete-generator hook type={} slot=0x17 class-index={}",
				type && type->name ? type->name : "unknown", count);
			return true;
		}

		RE::hkbGenerator* AsGenerator(RE::hkReferencedObject* a_object)
		{
			if (!a_object) {
				return nullptr;
			}
			const auto* type = a_object->GetClassType();
			for (unsigned depth = 0; type && depth < 32; ++depth, type = type->parent) {
				if (type->name && std::string_view(type->name) == "hkbGenerator") {
					return static_cast<RE::hkbGenerator*>(a_object);
				}
			}
			return nullptr;
		}
	}

	void Install()
	{
		installed = true;
		SKSE::log::info("Pose | root-generator playback ready; concrete class bound on request");
	}

	bool Begin(RE::PlayerCharacter* a_player, const GestureDef& a_def, const Bank& a_bank)
	{
		if (!installed || !a_player || current.load()) {
			return false;
		}
		RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
		if (!a_player->GetAnimationGraphManager(manager) || !manager) {
			return false;
		}
		const auto* camera = RE::PlayerCamera::GetSingleton();
		if (!camera || camera->IsInFirstPerson()) {
			return false;
		}
		auto* view = a_player->Get3D(false);
		if (!view) {
			return false;
		}
		auto session = std::make_shared<Session>();
		session->viewRoot = view;
		session->def = &a_def;
		session->banks[0] = a_bank;
		session->female = a_player->GetActorBase() && static_cast<int>(a_player->GetActorBase()->GetSex()) == 1;
		RE::BSSpinLockGuard guard(manager->GetRuntimeData().updateLock);
		for (const auto& graph : manager->graphs) {
			if (!graph || graph->holder != a_player || !Descendant(graph->rootNode, view)) {
				continue;
			}
			auto* character = &graph->characterInstance;
			auto* skeleton = character->setup ? character->setup->animationSkeleton.get() : nullptr;
			if (!skeleton || skeleton->bones.size() < 99 || skeleton->bones.size() > 512 ||
				skeleton->parentIndices.size() != skeleton->bones.size()) {
				continue;
			}
			session->mapping.fill(-1);
			for (std::size_t i = 0; i < kBones; ++i) {
				for (int j = 0; j < skeleton->bones.size(); ++j) {
					const char* name = skeleton->bones[j].name.c_str();
					if (name && std::string_view(name) == names[i]) {
						session->mapping[i] = j;
						break;
					}
				}
			}
			bool valid = true;
			for (std::size_t i = 0; i < kBones; ++i) {
				const int mapped = session->mapping[i], p = parents[i];
				if (mapped < 0 || (p >= 0 && skeleton->parentIndices[mapped] != session->mapping[static_cast<std::size_t>(p)])) {
					valid = false;
					break;
				}
			}
			if (!valid) {
				SKSE::log::error("Pose | bone mapping incompatible project={}", graph->projectName.c_str());
				continue;
			}
			session->character = character;
			session->behavior = character->behaviorGraph.get();
			if (!session->behavior) {
				continue;
			}
			auto* rootTemplate = session->behavior->rootGenerator.get();
			const auto* nodes = session->behavior->activeNodes;
			if (!rootTemplate || !nodes || nodes->empty() || nodes->size() > 32768) {
				SKSE::log::error("Pose | active root node list unavailable");
				continue;
			}
			const auto binding = ActiveRoot::Resolve<RE::hkbNode>(rootTemplate, *nodes);
			session->root = AsGenerator(binding.instance);
			if (!session->root || binding.ambiguous) {
				SKSE::log::error("Pose | active root mapping unavailable nodes={} matches={} ambiguous={}", nodes->size(),
					binding.matches, binding.ambiguous);
				continue;
			}
			if (!Attach(session->root)) {
				continue;
			}
			graphLease = graph;
			if (a_def.holdFootIK) {
				originalFootIK = graph->doFootIK;
				graph->doFootIK = 0;
				footOwned = true;
			}
			current.store(session, std::memory_order_release);
			SKSE::log::info("Pose | bound gesture={} project={} female={} nodes={} matches={}", a_def.name,
				graph->projectName.c_str(), session->female, nodes->size(), binding.matches);
			return true;
		}
		SKSE::log::error("Pose | third-person player graph unavailable");
		return false;
	}

	bool Retarget(const GestureDef& a_def, const Bank& a_bank)
	{
		const auto old = current.load();
		if (!old || !graphLease) {
			return false;
		}
		auto next = std::make_shared<Session>();
		next->behavior = old->behavior;
		next->character = old->character;
		next->root = old->root;
		next->mapping = old->mapping;
		next->viewRoot = old->viewRoot;
		next->female = old->female;
		next->def = &a_def;
		next->oldDef = old->def;
		next->banks[0] = a_bank;
		next->legWeight.store(old->legWeight.load(std::memory_order_acquire));
		next->mix.store(0.f);
		next->prev = old;
		if (a_def.holdFootIK && !footOwned) {
			originalFootIK = graphLease->doFootIK;
			graphLease->doFootIK = 0;
			footOwned = true;
		} else if (!a_def.holdFootIK && footOwned) {
			if (graphLease->doFootIK == 0) {
				graphLease->doFootIK = originalFootIK;
			}
			footOwned = false;
		}
		current.store(next, std::memory_order_release);
		SKSE::log::info("Pose | retargeted gesture={} (from {})", a_def.name, old->def ? old->def->name : "?");
		return true;
	}

	void SetBlend(float a_mix)
	{
		if (const auto session = current.load()) {
			session->mix.store(std::clamp(a_mix, 0.f, 1.f), std::memory_order_release);
		}
	}

	bool MatchesView(RE::PlayerCharacter* a_player, bool a_first)
	{
		const auto s = current.load();
		return s && !a_first && a_player && a_player->Get3D(false) == s->viewRoot;
	}

	void SetTime(float a_time, float a_weight)
	{
		if (const auto session = current.load()) {
			session->clock.store({ a_time, a_weight });
		}
		// The graph can re-enable its own foot adjustment between frames.
		if (graphLease && footOwned) {
			graphLease->doFootIK = 0;
		}
	}

	bool HasOutput()
	{
		const auto session = current.load();
		return session && session->writes.load(std::memory_order_acquire) > 0;
	}

	bool Active() { return static_cast<bool>(current.load()); }

	void HoldLegs(float a_weight)
	{
		if (const auto session = current.load()) {
			session->legWeight.store(std::clamp(a_weight, 0.f, 1.f), std::memory_order_release);
		}
	}

	void SetBank(const Bank& a_bank)
	{
		if (const auto session = current.load()) {
			const int next = 1 - session->bankIndex.load();
			session->banks[next] = a_bank;
			session->bankIndex.store(next, std::memory_order_release);
		}
	}

	void Reset()
	{
		const auto session = current.exchange(nullptr, std::memory_order_acq_rel);
		if (graphLease && footOwned && graphLease->doFootIK == 0) {
			graphLease->doFootIK = originalFootIK;
		}
		footOwned = false;
		graphLease.reset();
		if (session) {
			SKSE::log::info(
				"Pose | released calls={} owner-calls={} root-calls={} writes={} failures={} last-result={} output-bytes={} tracks={} pose-count={} pose-flags={}",
				session->calls.load(), session->ownerCalls.load(), session->rootCalls.load(), session->writes.load(),
				session->failures.load(), session->result.load(), session->outputBytes.load(), session->trackCount.load(),
				session->poseCount.load(), session->poseFlags.load());
		}
	}
}
