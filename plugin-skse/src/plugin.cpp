#include "LodestoneGuard.h"
#include "Papyrus.h"
#include "Touch/TouchSession.h"
#include "Touch/Tomes.h"
#include "Version.h"

namespace
{
	void InitLog()
	{
		auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		*path /= fmt::format("{}.log", LFW::Version::kProjectName);
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto logger = std::make_shared<spdlog::logger>(LFW::Version::kProjectName, std::move(sink));
		spdlog::set_default_logger(std::move(logger));
		spdlog::set_level(spdlog::level::info);
		spdlog::flush_on(spdlog::level::info);
	}

	// The talent points arrive when the player's Restoration rises, and not at the next load: the engine
	// event of a skill increase is filtered to Restoration and handed to the talent script as a mod event.
	class SkillSink final : public RE::BSTEventSink<RE::SkillIncrease::Event>
	{
	public:
		static SkillSink* Get()
		{
			static SkillSink instance;
			return std::addressof(instance);
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::SkillIncrease::Event* a_event, RE::BSTEventSource<RE::SkillIncrease::Event>*) override
		{
			if (a_event && a_event->actorValue == RE::ActorValue::kRestoration) {
				if (auto* source = SKSE::GetModCallbackEventSource()) {
					SKSE::ModCallbackEvent event{ "LFW_RestorationUp", "", 0.0f, nullptr };
					source->SendEvent(std::addressof(event));
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// Without the Lodestone nothing of this mod runs. Every load or new game says so in the log and marks the notice
	// as due; the HUD line itself waits until the Loading Menu and the Fader Menu are closed (see NoticeSink).
	std::atomic_bool g_noticeDue{ false };

	void TryNotice()
	{
		auto* ui = RE::UI::GetSingleton();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!ui || !LFW::LodestoneGuard::ShouldShowNotice(g_noticeDue.load(), ui->IsMenuOpen("Loading Menu"), ui->IsMenuOpen("Fader Menu"),
				player && player->Is3DLoaded())) {
			return;  // stays due for the next closing
		}
		if (g_noticeDue.exchange(false)) {
			RE::SendHUDMessage::ShowHUDMessage("Lifewarden needs the Lodestone mod. Install it to play with Lifewarden.");
			SKSE::log::info("Lodestone missing: the notice was shown to the player");
		}
	}

	class NoticeSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		static NoticeSink* Get()
		{
			static NoticeSink instance;
			return std::addressof(instance);
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (a_event && !a_event->opening && g_noticeDue.load() &&
				(a_event->menuName == "Loading Menu" || a_event->menuName == "Fader Menu")) {
				std::thread([] {
					std::this_thread::sleep_for(std::chrono::seconds(1));
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([] { TryNotice(); });
					}
				}).detach();
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void WarnWithoutLodestone()
	{
		const auto owed = LFW::LodestoneGuard::OwedOnLoad(LFW::LodestoneGuard::Present());
		if (owed.log) {
			SKSE::log::error("Lodestone.dll is not loaded: Lifewarden needs the Lodestone; its spells and talents are off for this game");
		}
		if (owed.notify) {
			g_noticeDue = true;
		}
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message) {
			return;
		}
		switch (a_message->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			// Once, before anything may call into the Lodestone class: it is only there when its DLL is loaded.
			if (!LFW::LodestoneGuard::Detect([](const wchar_t* a_name) { return ::GetModuleHandleW(a_name) != nullptr; })) {
				SKSE::log::error("Lodestone.dll is not loaded: Lifewarden needs the Lodestone and will do nothing without it");
				if (auto* ui = RE::UI::GetSingleton()) {
					ui->AddEventSink(static_cast<RE::BSTEventSink<RE::MenuOpenCloseEvent>*>(NoticeSink::Get()));
				}
			}
			LFW::Touch::Install();
			LFW::Tomes::Install();
			if (auto* source = RE::SkillIncrease::GetEventSource()) {
				source->AddEventSink(static_cast<RE::BSTEventSink<RE::SkillIncrease::Event>*>(SkillSink::Get()));
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			LFW::Touch::OnLifecycle();
			WarnWithoutLodestone();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	if (a_skse->IsEditor() || REL::Module::IsVR()) {
		return false;
	}
	InitLog();
	SKSE::Init(a_skse, false);
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	SKSE::GetPapyrusInterface()->Register(LFW::Papyrus::Register);
	auto* serialization = SKSE::GetSerializationInterface();
	serialization->SetUniqueID('LFWD');
	serialization->SetSaveCallback(LFW::Touch::SaveEffects);
	serialization->SetLoadCallback(LFW::Touch::LoadEffects);
	serialization->SetRevertCallback([](SKSE::SerializationInterface*) { LFW::Touch::RevertEffects(); });
	SKSE::log::info("{} {} loaded runtime={}", LFW::Version::kProjectName, LFW::Version::kString, a_skse->RuntimeVersion().string());
	return true;
}
