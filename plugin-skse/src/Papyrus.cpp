#include "Papyrus.h"

#include "LodestoneGuard.h"

#include "Touch/CostLedger.h"
#include "Touch/ShadowArt.h"
#include "Touch/Tuning.h"
#include "Touch/TouchSession.h"
#include "Touch/XpPay.h"
#include "Version.h"

namespace LFW::Papyrus
{
	namespace
	{
		void NoteCost(RE::StaticFunctionTag*, std::int32_t a_id, float a_cost)
		{
			Touch::CostLedger::Instance().Note(a_id, a_cost);
		}

		float TakeCost(RE::StaticFunctionTag*, std::int32_t a_id)
		{
			return Touch::CostLedger::Instance().Take(a_id);
		}

		std::int32_t StartTouch(RE::StaticFunctionTag*, RE::Actor* a_target)
		{
			return Touch::Start(a_target);
		}

		std::int32_t StartRenewal(RE::StaticFunctionTag*, RE::Actor* a_target)
		{
			return Touch::StartRenewal(a_target);
		}

		RE::Actor* RenewalApply(RE::StaticFunctionTag*, std::int32_t a_id, RE::Actor* a_target)
		{
			return Touch::ApplyRenewal(a_id, a_target);
		}

		void RenewalDelivered(RE::StaticFunctionTag*, std::int32_t a_id, RE::Actor* a_target)
		{
			Touch::RenewalDelivered(a_id, a_target);
		}

		std::int32_t StartAegis(RE::StaticFunctionTag*, RE::Actor* a_target)
		{
			return Touch::StartAegis(a_target);
		}

		std::int32_t ShieldApply(RE::StaticFunctionTag*, std::int32_t a_id, RE::Actor* a_target)
		{
			return Touch::ApplyShield(a_id, a_target);
		}

		bool ShieldEndsPending(RE::StaticFunctionTag*)
		{
			return Touch::ShieldEndsPending();
		}

		std::int32_t StartMercy(RE::StaticFunctionTag*, RE::Actor* a_target)
		{
			return Touch::StartMercy(a_target);
		}

		void MercyResult(RE::StaticFunctionTag*, std::int32_t a_id, bool a_cured)
		{
			Touch::MercyResult(a_id, a_cured);
		}

		std::int32_t StartChain(RE::StaticFunctionTag*, RE::Actor* a_target)
		{
			return Touch::StartChain(a_target);
		}

		bool ChainBegin(RE::StaticFunctionTag*, std::int32_t a_id, RE::Actor* a_first, std::vector<RE::Actor*> a_members,
			float a_radius, std::int32_t a_jumps, float a_loss, float a_magnitude)
		{
			return Touch::ChainBegin(a_id, a_first, a_members, a_radius, a_jumps, a_loss, a_magnitude);
		}

		std::int32_t StartBlessing(RE::StaticFunctionTag*)
		{
			return Touch::StartBlessing();
		}

		bool BlessingBegin(RE::StaticFunctionTag*, std::int32_t a_id, std::vector<RE::Actor*> a_members)
		{
			return Touch::BlessingBegin(a_id, a_members);
		}

		bool ChainResult(RE::StaticFunctionTag*, std::int32_t a_id, std::int32_t a_hop, bool a_applied)
		{
			return Touch::ChainResult(a_id, a_hop, a_applied);
		}

		void SetTouchTarget(RE::StaticFunctionTag*, std::int32_t a_id, RE::Actor* a_target)
		{
			Touch::SetTarget(a_id, a_target);
		}

		void CancelTouch(RE::StaticFunctionTag*, std::int32_t a_id)
		{
			Touch::Cancel(a_id);
		}

		void Log(RE::StaticFunctionTag*, RE::BSFixedString a_text)
		{
			SKSE::log::info("[script] {}", a_text.c_str());
		}

		bool IsDowned(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			const auto* state = a_actor ? a_actor->AsActorState() : nullptr;
			return state && state->IsBleedingOut();
		}

		// The points to hand to Game.AdvanceSkill for a part of a hand spell (table of Touch/Xp.h; one log line).
		float XpPoints(RE::StaticFunctionTag*, RE::SpellItem* a_hand, float a_part, std::int32_t a_devotion)
		{
			return Touch::XpPoints(a_hand, a_part, a_devotion);
		}

		bool SetTuning(RE::StaticFunctionTag*, RE::BSFixedString a_key, float a_value)
		{
			const bool known = Touch::Tuning::Set(a_key.c_str(), a_value);
			SKSE::log::info("Tuning {} = {:.2f}{}", a_key.c_str(), a_value, known ? "" : " (unknown key)");
			return known;
		}

		float Reach(RE::StaticFunctionTag*)
		{
			return Touch::Tuning::Reach();
		}

		void TwilightEnable(RE::StaticFunctionTag*, bool a_on)
		{
			Touch::Shadow::TwilightEnable(a_on);
		}

		void TwilightCure(RE::StaticFunctionTag*)
		{
			Touch::Shadow::TwilightCure();
		}

		void ChainHealed(RE::StaticFunctionTag*, std::int32_t a_id, float a_healed, float a_magnitude)
		{
			Touch::ChainHealed(a_id, a_healed, a_magnitude);
		}

		// Is the Lodestone in the process? A script that would call into it asks first.
		bool LodestoneLoaded(RE::StaticFunctionTag*)
		{
			return LodestoneGuard::Present();
		}

		// A talent that makes a hand spell cheaper: the cost the record carries (the spells here all have the
		// cost-override flag), set in memory; the script writes it again on every load.
		void SetSpellCost(RE::StaticFunctionTag*, RE::SpellItem* a_spell, std::int32_t a_cost)
		{
			if (a_spell && a_cost > 0) {
				a_spell->data.costOverride = a_cost;
			}
		}

		// Talent points: the Intelligence Matters bonus, read by the DLL through the VM so no script of ours
		// names the other mod. 1 point per 10 of permanent INT, up to 10. Zero without the mod, with a line in the log once.
		std::int32_t ImBonus(RE::StaticFunctionTag*)
		{
			static bool reported = false;
			const auto fail = [](const char* a_why) {
				if (!reported) {
					reported = true;
					SKSE::log::info("Talent points: no Intelligence Matters bonus ({})", a_why);
				}
				return 0;
			};
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* handler = RE::TESDataHandler::GetSingleton();
			if (!vm || !handler) {
				return fail("no VM");
			}
			auto* quest = handler->LookupForm<RE::TESQuest>(0x801, "IntelligenceMatters_Core.esp"sv);
			if (!quest) {
				return fail("plugin or quest absent");
			}
			auto* policy = vm->GetObjectHandlePolicy();
			if (!policy) {
				return fail("no handle policy");
			}
			const auto handle = policy->GetHandleForObject(quest->GetFormType(), quest);
			if (handle == policy->EmptyHandle()) {
				return fail("no handle");
			}
			RE::BSTSmartPointer<RE::BSScript::Object> object;
			if (!vm->FindBoundObject(handle, "IM_Core", object) || !object) {
				return fail("script IM_Core not bound");
			}
			const auto* value = object->GetVariable(RE::BSFixedString("::BaseIntelligence_var"));
			if (!value || !value->IsFloat()) {
				return fail("property BaseIntelligence unreadable");
			}
			const auto points = static_cast<std::int32_t>(std::floor(value->GetFloat() / 10.0f));
			return std::clamp(points, 0, 10);
		}

		// major * 10000 + minor * 100 + patch
		std::int32_t GetVersion(RE::StaticFunctionTag*)
		{
			return static_cast<std::int32_t>(Version::kMajor * 10000 + Version::kMinor * 100 + Version::kPatch);
		}
	}

	bool Register(RE::BSScript::IVirtualMachine* a_vm)
	{
		constexpr auto script = "LFW_Native"sv;
		a_vm->RegisterFunction("NoteCost"sv, script, NoteCost);
		a_vm->RegisterFunction("TakeCost"sv, script, TakeCost);
		a_vm->RegisterFunction("StartTouch"sv, script, StartTouch);
		a_vm->RegisterFunction("StartRenewal"sv, script, StartRenewal);
		a_vm->RegisterFunction("RenewalApply"sv, script, RenewalApply);
		a_vm->RegisterFunction("RenewalDelivered"sv, script, RenewalDelivered);
		a_vm->RegisterFunction("StartAegis"sv, script, StartAegis);
		a_vm->RegisterFunction("ShieldApply"sv, script, ShieldApply);
		a_vm->RegisterFunction("ShieldEndsPending"sv, script, ShieldEndsPending);
		a_vm->RegisterFunction("StartMercy"sv, script, StartMercy);
		a_vm->RegisterFunction("MercyResult"sv, script, MercyResult);
		a_vm->RegisterFunction("StartChain"sv, script, StartChain);
		a_vm->RegisterFunction("ChainBegin"sv, script, ChainBegin);
		a_vm->RegisterFunction("ChainResult"sv, script, ChainResult);
		a_vm->RegisterFunction("StartBlessing"sv, script, StartBlessing);
		a_vm->RegisterFunction("BlessingBegin"sv, script, BlessingBegin);
		a_vm->RegisterFunction("SetTouchTarget"sv, script, SetTouchTarget);
		a_vm->RegisterFunction("CancelTouch"sv, script, CancelTouch);
		a_vm->RegisterFunction("IsDowned"sv, script, IsDowned);
		a_vm->RegisterFunction("GetVersion"sv, script, GetVersion);
		a_vm->RegisterFunction("ImBonus"sv, script, ImBonus);
		a_vm->RegisterFunction("SetSpellCost"sv, script, SetSpellCost);
		a_vm->RegisterFunction("LodestoneLoaded"sv, script, LodestoneLoaded);
		a_vm->RegisterFunction("Log"sv, script, Log);
		a_vm->RegisterFunction("XpPoints"sv, script, XpPoints);
		a_vm->RegisterFunction("ChainHealed"sv, script, ChainHealed);
		a_vm->RegisterFunction("SetTuning"sv, script, SetTuning);
		a_vm->RegisterFunction("Reach"sv, script, Reach);
		a_vm->RegisterFunction("TwilightEnable"sv, script, TwilightEnable);
		a_vm->RegisterFunction("TwilightCure"sv, script, TwilightCure);
		return true;
	}
}
