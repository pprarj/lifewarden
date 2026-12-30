#include "Touch/XpPay.h"

#include "Touch/Xp.h"

namespace LFW::Touch
{
	namespace
	{
		struct Done : RE::BSScript::IStackCallbackFunctor
		{
			void operator()(RE::BSScript::Variable) override {}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
		};

		// The multiplier the game applies to what Game.AdvanceSkill is given, read from the record of the skill.
		float UseMult()
		{
			auto* info = RE::ActorValueList::GetActorValueInfo(RE::ActorValue::kRestoration);
			return info && info->skill ? info->skill->useMult : 0.f;
		}
	}

	float XpPoints(RE::SpellItem* a_spell, float a_part, std::int32_t a_devotion)
	{
		const auto* row = a_spell ? Xp::Find(a_spell->GetFormID() & 0xFFFu) : nullptr;
		if (!row) {
			SKSE::log::error("XP NOT granted: {:08X} is not a hand spell of the table", a_spell ? a_spell->GetFormID() : 0u);
			return 0.f;
		}
		const float mult = UseMult();
		const float value = Xp::Worth(*row, a_part, a_devotion);
		const float points = Xp::Points(*row, a_part, a_devotion, mult);
		if (!(mult > 0.f)) {
			SKSE::log::error("XP NOT granted spell={}: the use multiplier of Restoration is {:.3f}", row->name, mult);
			return 0.f;
		}
		SKSE::log::info("XP spell={} part={:.3f} devotion={} value={:.2f} usemult={:.2f} points={:.2f}", row->name, a_part, a_devotion,
			value, mult, points);
		return points;
	}

	void SelflessGive(float a_healed)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm) {
			return;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new Done() };
		if (!vm->DispatchStaticCall(RE::BSFixedString("LFW_Mara"), RE::BSFixedString("SelflessGive"),
				RE::MakeFunctionArguments(std::move(a_healed)), done)) {
			SKSE::log::error("Selfless: the VM refused LFW_Mara.SelflessGive");
		}
	}

	void PayXp(std::uint32_t a_hand, float a_part)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		bool sent = false;
		if (vm) {
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> done{ new Done() };
			sent = vm->DispatchStaticCall(RE::BSFixedString("LFW_Mara"), RE::BSFixedString("PayXPId"),
				RE::MakeFunctionArguments(static_cast<std::int32_t>(a_hand), std::move(a_part)), done);
		}
		if (!sent) {
			SKSE::log::error("XP NOT granted hand={:03X}: the VM refused LFW_Mara.PayXPId (vm={})", a_hand, vm != nullptr);
		}
	}
}
