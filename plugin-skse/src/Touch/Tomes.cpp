#include "Touch/Tomes.h"

#include <cstring>

namespace LFW::Tomes
{
	namespace
	{
		constexpr const char* kPluginName = "Lifewarden.esl";

		// The entries of a leveled list are read through the pointer and the count of the list, as the engine reads them;
		// whether the engine's block has SimpleArray's size word in front is looked at in AddTo (PlanBlock), not assumed.
		RE::LEVELED_OBJECT*& EntriesOf(RE::TESLevItem* a_list)
		{
			static_assert(sizeof(a_list->entries) == sizeof(void*));
			return *reinterpret_cast<RE::LEVELED_OBJECT**>(&a_list->entries);
		}

		void AddTo(const ListDef& a_def, RE::TESDataHandler* a_handler)
		{
			auto* list = RE::TESForm::LookupByID<RE::TESLevItem>(a_def.id);
			if (!list) {
				SKSE::log::warn("Tomes list {:08X} {} not found: its books are not added", a_def.id, a_def.name);
				return;
			}
			const unsigned before = list->numEntries;
			auto*& entries = EntriesOf(list);
			if (!entries && before > 0) {
				SKSE::log::warn("Tomes list {:08X} {} has {} entries and no block: left alone", a_def.id, a_def.name, before);
				return;
			}
			RE::TESObjectBOOK* add[3]{};
			unsigned toAdd = 0;
			unsigned present = 0, full = 0, missing = 0;
			unsigned count = before;
			for (auto id : a_def.books) {
				auto* book = a_handler->LookupForm<RE::TESObjectBOOK>(id, kPluginName);
				if (!book) {
					++missing;
					continue;
				}
				bool there = false;
				for (unsigned i = 0; i < before; ++i) {
					if (entries[i].form == book) {
						there = true;
						break;
					}
				}
				switch (Decide(count, there)) {
				case EntryStep::kAdd:
					add[toAdd++] = book;
					++count;
					break;
				case EntryStep::kPresent:
					++present;
					break;
				case EntryStep::kFull:
					++full;
					break;
				}
			}
			bool head = false;
			if (toAdd > 0) {
				// A new block: the old one is left where it is (the loader allocated it, and nothing here knows with
				// which allocator), a few hundred bytes once per boot. The lists live as long as the game. If the old
				// block carries the size word SimpleArray expects in front of it, the new one gets the same.
				std::size_t oldWord = 0;
				if (before > 0 && entries) {
					oldWord = *(reinterpret_cast<const std::size_t*>(entries) - 1);
				}
				const auto plan = PlanBlock(before, toAdd, entries != nullptr, oldWord, sizeof(RE::LEVELED_OBJECT));
				head = plan.withHead;
				auto* raw = static_cast<std::uint8_t*>(RE::malloc(plan.bytes));
				if (!raw) {
					SKSE::log::error("Tomes list {:08X} {}: no memory for {} bytes", a_def.id, a_def.name, plan.bytes);
					return;
				}
				std::memset(raw, 0, plan.bytes);
				if (plan.withHead) {
					*reinterpret_cast<std::size_t*>(raw) = plan.headValue;
				}
				auto* block = reinterpret_cast<RE::LEVELED_OBJECT*>(raw + plan.entriesAt);
				if (before > 0) {
					std::memcpy(block, entries, sizeof(RE::LEVELED_OBJECT) * before);
				}
				for (unsigned k = 0; k < toAdd; ++k) {
					auto& entry = block[before + k];
					entry.form = add[k];
					entry.count = 1;
					entry.level = 1;
					entry.itemExtra = nullptr;
				}
				entries = block;  // the block first, the count after: a reader never sees a count with no entry behind it
				list->numEntries = static_cast<std::uint8_t>(before + toAdd);
			}
			SKSE::log::info("Tomes list {:08X} {} before={} after={} added={} present={} full={} missing={} head={}", a_def.id, a_def.name, before,
				static_cast<unsigned>(list->numEntries), toAdd, present, full, missing, head ? 1 : 0);
		}
	}

	void Install()
	{
		auto* handler = RE::TESDataHandler::GetSingleton();
		if (!handler) {
			SKSE::log::error("Tomes: no data handler, the books are not added to any list");
			return;
		}
		for (const auto& def : kLists) {
			AddTo(def, handler);
		}
	}
}
