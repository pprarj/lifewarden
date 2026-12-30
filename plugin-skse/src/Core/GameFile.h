// GameFile.h
// Lifewarden
//
// Asks the game whether it has a file, loose or in an archive. The only place
// that builds CommonLib's BSResourceNiBinaryStream.
//
// CommonLib's destructor lets the file go twice: it calls the game's, which
// closes the file and gives its reference back but leaves the pointer there,
// and then the member that holds the pointer gives it back again, on memory
// already freed. Here the game's destructor runs once and whole, and the
// members' never do. Emptying the pointer first would not do: the game's
// closes nothing then.

#pragma once

#include <cstdint>
#include <memory>
#include <new>
#include <string>

namespace LFW::Core
{
	namespace Detail
	{
		inline void LetGo(RE::BSResourceNiBinaryStream& a_file)
		{
			using func_t = void(RE::BSResourceNiBinaryStream*);
			static REL::Relocation<func_t> func{ RELOCATION_ID(69638, 71016) };  // the ids of CommonLib's own dtor()
			func(std::addressof(a_file));
		}

		inline std::uint32_t References(const RE::BSResource::Stream& a_stream) { return a_stream.GetFlags() >> 12; }
	}

	// On the game thread. True when the game has the file.
	inline bool GameHasFile(const std::string& a_path)
	{
		union Holder
		{
			Holder() {}
			~Holder() {}
			RE::BSResourceNiBinaryStream file;
		} holder;

		::new (static_cast<void*>(std::addressof(holder.file))) RE::BSResourceNiBinaryStream(a_path);
		const bool good = holder.file.good();

		// The first file of a session says in the log what its end did: two
		// references of ours keep it readable after, whatever that was.
		static bool s_told = false;
		if (s_told || !holder.file.stream) {
			Detail::LetGo(holder.file);
			return good;
		}
		s_told = true;
		const auto one = holder.file.stream;
		const auto two = one;
		const auto before = Detail::References(*one);
		Detail::LetGo(holder.file);
		const auto after = Detail::References(*one);
		const int  n = static_cast<int>(before) - static_cast<int>(after);
		if (n == 1) {
			SKSE::log::info("Game file: the first one was let go {} time(s) ({} before, {} after, 2 of them ours)", n, before, after);
		} else {
			SKSE::log::warn("Game file: the first one was let go {} time(s) ({} before, {} after, 2 of them ours)", n, before, after);
		}
		(void)two;
		return good;
	}
}
