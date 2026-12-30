#pragma once

// The nine spell tomes of the mod and the vanilla lists that carry them. The plugin only holds the books; at every
// boot, after the data is loaded, the DLL appends them to the in-memory entries of the vanilla Restoration tome lists
// (the same lists the Creation Club packs feed), so nothing goes to the save and no vanilla record is overridden.
// The decision of one entry is engine-free and tested on the host.

#include <array>
#include <cstddef>
#include <cstdint>

namespace LFW::Tomes
{
	// The count of entries of a leveled list is a byte: a list never holds more than this.
	inline constexpr unsigned kMaxEntries = 255;

	enum class EntryStep
	{
		kAdd,      // the book goes in
		kPresent,  // already there: nothing to do (the second call of one boot, or another mod put it)
		kFull      // no room in the list: warn and go on
	};

	inline constexpr EntryStep Decide(unsigned a_count, bool a_present)
	{
		if (a_present) {
			return EntryStep::kPresent;
		}
		return a_count >= kMaxEntries ? EntryStep::kFull : EntryStep::kAdd;
	}


	// The new block of a list. CommonLib's SimpleArray keeps its size in the 8 bytes in front of the data; the headers do
	// not say whether the engine's own block has that word, so the old block is looked at: with entries and a word in
	// front equal to the count, the new block is built the same way (word first, entries after), so a reader that goes
	// through SimpleArray, or frees by the head, finds what it expects. Otherwise the block is bare, as before.
	struct BlockPlan
	{
		bool withHead;            // the size word goes in front of the entries
		std::size_t bytes;        // the whole allocation
		std::size_t entriesAt;    // byte offset of the first entry
		std::size_t headValue;    // what the word holds (the new total of entries); 0 when there is no word
	};

	inline constexpr BlockPlan PlanBlock(unsigned a_before, unsigned a_toAdd, bool a_oldHasBlock, std::size_t a_oldWord,
		std::size_t a_entrySize, std::size_t a_wordSize = sizeof(std::size_t))
	{
		const bool head = a_before > 0 && a_oldHasBlock && a_oldWord == a_before;
		const std::size_t total = static_cast<std::size_t>(a_before) + a_toAdd;
		return BlockPlan{ head, a_entrySize * total + (head ? a_wordSize : 0), head ? a_wordSize : 0, head ? total : 0 };
	}

	struct ListDef
	{
		std::uint32_t id;                        // FormID in Skyrim.esm
		const char* name;                        // EditorID, for the log
		std::array<std::uint32_t, 3> books;      // object ids in Lifewarden.esl
	};

	// Apprentice: 0x853-0x855. Adept: 0x856-0x858. Expert: 0x859-0x85B. The loot lists carry the same books as the
	// vendor list of their level.
	inline constexpr std::array<ListDef, 5> kLists{ {
		{ 0x0A2981, "LItemSpellTomes25AllRestoration", { 0x853, 0x854, 0x855 } },
		{ 0x0A2990, "LItemSpellTOmes50AllRestoration", { 0x856, 0x857, 0x858 } },
		{ 0x0A2734, "LItemSpellTOmes50Restoration", { 0x856, 0x857, 0x858 } },
		{ 0x0A2986, "LItemSpellTomes75AllRestoration", { 0x859, 0x85A, 0x85B } },
		{ 0x0A2739, "LItemSpellTomes75Restoration", { 0x859, 0x85A, 0x85B } },
	} };

	// DataLoaded: append the books to the lists, one log line per list.
	void Install();
}
