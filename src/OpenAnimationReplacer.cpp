#include "OpenAnimationReplacer.h"

#include "ActiveClip.h"
#include "DetectedProblems.h"
#include "MergeMapperPluginAPI.h"
#include "Offsets.h"
#include "Parsing.h"
#include "ReplacementAnimation.h"
#include "Settings.h"
#include "UI/UIMain.h"
#include "UI/UIManager.h"
#include "Utils.h"

#include <ranges>

bool OpenAnimationReplacer::StateDataUpdate(float a_deltaTime)
{
	return _conditionStateData.UpdateData(a_deltaTime);
}

bool OpenAnimationReplacer::StateDataOnLoopOrEcho(RE::ObjectRefHandle a_refHandle, ActiveClip* a_activeClip, bool a_bIsEcho)
{
	return _conditionStateData.OnLoopOrEcho(a_refHandle, a_activeClip, a_bIsEcho);
}

bool OpenAnimationReplacer::StateDataClearRefrData(RE::ObjectRefHandle a_refHandle)
{
	return _conditionStateData.ClearRefrData(a_refHandle);
}

void OpenAnimationReplacer::StateDataClearData()
{
	_conditionStateData.Clear();
}

void OpenAnimationReplacer::OnDataLoaded()
{
	if (Settings::bShowWelcomeBanner) {
		UI::UIManager::GetSingleton().DisplayWelcomeBanner();
	}

	CreateReplacerMods();

	if (Settings::bLoadDefaultBehaviorsInMainMenu && !Settings::bDisablePreloading) {
		InitDefaultProjects();
	}
}

ReplacementAnimation* OpenAnimationReplacer::GetReplacementAnimation(RE::hkbCharacterStringData* a_stringData, RE::hkbClipGenerator* a_clipGenerator, uint16_t a_originalIndex, RE::TESObjectREFR* a_refr) const
{
	if (a_refr) {
		if (const auto projectData = GetReplacerProjectData(a_stringData)) {
			return projectData->EvaluateConditionsAndGetReplacementAnimation(a_clipGenerator, a_originalIndex, a_refr);
		}
	}

	return nullptr;
}

ReplacementAnimation* OpenAnimationReplacer::GetReplacementAnimation(RE::hkbCharacter* a_character, RE::hkbClipGenerator* a_clipGenerator, uint16_t a_originalIndex) const
{
	if (bIsPreLoading) {
		return nullptr;
	}

	if (a_originalIndex != static_cast<uint16_t>(-1)) {
		if (const auto stringData = Utils::GetStringDataFromHkbCharacter(a_character)) {
			const RE::BShkbAnimationGraph* animGraph = SKSE::stl::adjust_pointer<RE::BShkbAnimationGraph>(a_character, -0xC0);
			RE::Actor* actor = animGraph->holder;

			return GetReplacementAnimation(stringData, a_clipGenerator, a_originalIndex, actor);
		}
	}

	return nullptr;
}

bool OpenAnimationReplacer::HasProcessedData(RE::hkbCharacterStringData* a_stringData) const
{
	ReadLocker locker(_dataLock);

	return _processedDatas.contains(a_stringData);
}

void OpenAnimationReplacer::MarkDataAsProcessed(RE::hkbCharacterStringData* a_stringData)
{
	WriteLocker locker(_dataLock);

	_processedDatas.insert(a_stringData);
}

bool OpenAnimationReplacer::HasReplacementData(RE::hkbCharacterStringData* a_stringData) const
{
	ReadLocker locker(_dataLock);

	return _replacerProjectDatas.contains(a_stringData);
}

bool OpenAnimationReplacer::RemoveReplacementData(RE::hkbCharacterStringData* a_stringData)
{
	WriteLocker locker(_dataLock);

	return _replacerProjectDatas.erase(a_stringData);
}

ReplacerMod* OpenAnimationReplacer::GetReplacerMod(std::string_view a_path) const
{
	ReadLocker locker(_modLock);

	const auto it = _replacerMods.find(a_path.data());
	if (it != _replacerMods.end()) {
		return it->second.get();
	}

	return nullptr;
}

ReplacerMod* OpenAnimationReplacer::GetReplacerModByName(std::string_view a_name) const
{
	ReadLocker locker(_replacerModNameLock);

	const auto it = _replacerModNameMap.find(a_name.data());
	if (it != _replacerModNameMap.end()) {
		return it->second;
	}

	return nullptr;
}

void OpenAnimationReplacer::AddReplacerMod(std::string_view a_path, std::unique_ptr<ReplacerMod>& a_replacerMod)
{
	auto ptr = a_replacerMod.get();

	{
		WriteLocker locker(_modLock);

		_replacerMods.emplace(a_path, std::move(a_replacerMod));
	}

	{
		WriteLocker locker(_replacerModNameLock);

		_replacerModNameMap.emplace(ptr->GetName(), ptr);
	}
}

ReplacerMod* OpenAnimationReplacer::GetOrCreateLegacyReplacerMod()
{
	if (!_legacyReplacerMod) {
		_legacyReplacerMod = std::make_unique<ReplacerMod>(""sv, "Legacy"sv, ""sv, "All mods structured in Dynamic Animation Replacer's format."sv, true);
	}

	return _legacyReplacerMod.get();
}

void OpenAnimationReplacer::OnReplacerModNameChanged(std::string_view a_previousName, ReplacerMod* a_replacerMod)
{
	WriteLocker locker(_replacerModNameLock);

	auto handle = _replacerModNameMap.extract(a_previousName.data());
	handle.key() = a_replacerMod->GetName();
	_replacerModNameMap.insert(std::move(handle));
}

void OpenAnimationReplacer::InitializeReplacementAnimations(RE::hkbCharacterStringData* a_stringData) const
{
	if (const auto projectData = GetReplacerProjectData(a_stringData)) {
		projectData->ForEach([](auto a_animationReplacements) {
			a_animationReplacements->TestInterruptible();
			a_animationReplacements->TestReplaceOnEcho();
			a_animationReplacements->SortByPriority();
		});
	}
}

AnimationReplacements* OpenAnimationReplacer::GetReplacements(RE::hkbCharacter* a_character, uint16_t a_originalIndex) const
{
	if (a_originalIndex != static_cast<uint16_t>(-1)) {
		if (const auto stringData = Utils::GetStringDataFromHkbCharacter(a_character)) {
			if (const auto replacerProjectData = GetReplacerProjectData(stringData)) {
				return replacerProjectData->GetAnimationReplacements(a_originalIndex);
			}
		}
	}

	return nullptr;
}

ActiveClip* OpenAnimationReplacer::GetActiveClip(RE::hkbClipGenerator* a_clipGenerator) const
{
	ReadLocker locker(_activeClipsLock);

	if (const auto search = _activeClips.find(a_clipGenerator); search != _activeClips.end()) {
		return search->second.get();
	}

	return nullptr;
}

std::shared_ptr<ActiveClip> OpenAnimationReplacer::GetActiveClipSharedPtr(RE::hkbClipGenerator* a_clipGenerator) const
{
	ReadLocker locker(_activeClipsLock);

	if (const auto search = _activeClips.find(a_clipGenerator); search != _activeClips.end()) {
		return search->second;
	}

	return nullptr;
}

ActiveClip* OpenAnimationReplacer::GetActiveClipForRefr(RE::TESObjectREFR* a_refr) const
{
	ReadLocker locker(_activeClipsLock);

	if (const auto search = std::ranges::find_if(_activeClips, [&](const auto& pair) {
			return pair.second->GetRefr() == a_refr;
		});
		search != _activeClips.end()) {
		return search->second.get();
	}

	return nullptr;
}

ActiveClip* OpenAnimationReplacer::GetActiveClipWithPredicate(std::function<bool(const ActiveClip*)> a_pred) const
{
	ReadLocker locker(_activeClipsLock);

	if (const auto search = std::ranges::find_if(_activeClips, [&](const auto& pair) {
			return a_pred(pair.second.get());
		});
		search != _activeClips.end()) {
		return search->second.get();
	}

	return nullptr;
}

std::vector<ActiveClip*> OpenAnimationReplacer::GetActiveClipsForRefr(RE::TESObjectREFR* a_refr) const
{
	std::vector<ActiveClip*> results;

	ReadLocker locker(_activeClipsLock);

	if (const auto search = std::ranges::find_if(_activeClips, [&](const auto& pair) {
			return pair.second->GetRefr() == a_refr;
		});
		search != _activeClips.end()) {
		results.emplace_back(search->second.get());
	}

	return results;
}

ActiveClip* OpenAnimationReplacer::AddOrGetActiveClip(RE::hkbClipGenerator* a_clipGenerator, const RE::hkbContext& a_context, bool& a_bOutAdded)
{
	WriteLocker locker(_activeClipsLock);

	auto [newClipIt, result] = _activeClips.try_emplace(a_clipGenerator, nullptr);
	if (result) {
		newClipIt->second = std::make_shared<ActiveClip>(a_clipGenerator, a_context.character, a_context.behavior);
	}

	a_bOutAdded = result;
	return newClipIt->second.get();
}

void OpenAnimationReplacer::RemoveActiveClip(RE::hkbClipGenerator* a_clipGenerator)
{
	std::shared_ptr<ActiveClip> activeClip = nullptr;

	{
		WriteLocker locker(_activeClipsLock);

		if (const auto search = _activeClips.find(a_clipGenerator); search != _activeClips.end()) {
			if (!search->second->IsTransitioning()) {
				activeClip = search->second;  // keep it alive until we release the lock
				_activeClips.erase(search);
			}
		}
	}
}

void OpenAnimationReplacer::OnClipGeneratorDestroyed(RE::hkbClipGenerator* a_clipGenerator)
{
	std::shared_ptr<ActiveClip> activeClip = nullptr;

	{
		WriteLocker locker(_activeClipsLock);

		if (const auto search = _activeClips.find(a_clipGenerator); search != _activeClips.end()) {
			activeClip = search->second;
			_activeClips.erase(search);
		}
	}

	if (activeClip) {
		logger::info("Removing ActiveClip for destroyed clip generator");
		activeClip->OnClipGeneratorDestroyed();
	}
}

void OpenAnimationReplacer::OnSynchronizedClipGeneratorDestroyed(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator)
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	for (auto& activeSynchronizedAnimation : _activeSynchronizedAnimations | std::views::values) {
		activeSynchronizedAnimation->OnSynchronizedClipGeneratorDestroyed(a_synchronizedClipGenerator);
	}
}

void OpenAnimationReplacer::ForEachActiveClip(const std::function<void(ActiveClip*)>& a_func) const
{
	ReadLocker locker(_activeClipsLock);

	for (auto& activeClip : _activeClips | std::views::values) {
		a_func(activeClip.get());
	}
}

void OpenAnimationReplacer::OnActiveClipLoopOrEcho(ActiveClip* a_activeClip, bool a_bIsEcho)
{
	const auto refr = a_activeClip->GetRefr();

	WriteLocker locker(_stateDataLock);

	for (auto it = _registeredStateDatas.begin(); it != _registeredStateDatas.end();) {
		const auto registeredStateDataContainer = *it;
		if (!registeredStateDataContainer->StateDataOnLoopOrEcho(refr->GetHandle(), a_activeClip, a_bIsEcho)) {
			it = _registeredStateDatas.erase(it);
		} else {
			++it;
		}
	}
}

ActiveSynchronizedAnimation* OpenAnimationReplacer::GetActiveSynchronizedAnimationForRefr(RE::TESObjectREFR* a_refr) const
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	if (const auto search = std::ranges::find_if(_activeSynchronizedAnimations, [&](const auto& pair) {
			return pair.second->HasRef(a_refr);
		});
		search != _activeSynchronizedAnimations.end()) {
		return search->second.get();
	}

	return nullptr;
}

std::shared_ptr<ActiveSynchronizedAnimation> OpenAnimationReplacer::AddOrGetActiveSynchronizedAnimation(RE::BGSSynchronizedAnimationInstance* a_synchronizedAnimationInstance)
{
	WriteLocker locker(_activeSynchronizedAnimationsLock);

	if (_activeSynchronizedAnimations.erase(a_synchronizedAnimationInstance) > 0) {
		logger::info("Discarding stale synchronized animation data for reused instance");
	}

	auto newClipIt = _activeSynchronizedAnimations.emplace(a_synchronizedAnimationInstance, nullptr).first;
	newClipIt->second = std::make_shared<ActiveSynchronizedAnimation>(a_synchronizedAnimationInstance);

	return newClipIt->second;
}

std::shared_ptr<ActiveSynchronizedAnimation> OpenAnimationReplacer::GetActiveSynchronizedAnimation(RE::BGSSynchronizedAnimationInstance* a_synchronizedAnimationInstance)
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	if (const auto search = _activeSynchronizedAnimations.find(a_synchronizedAnimationInstance); search != _activeSynchronizedAnimations.end()) {
		return search->second;
	}

	return nullptr;
}

void OpenAnimationReplacer::RemoveActiveSynchronizedAnimation(RE::BGSSynchronizedAnimationInstance* a_synchronizedAnimationInstance)
{
	WriteLocker locker(_activeSynchronizedAnimationsLock);

	_activeSynchronizedAnimations.erase(a_synchronizedAnimationInstance);
}

void OpenAnimationReplacer::OnSynchronizedClipPreUpdate(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator, const RE::hkbContext& a_context, float a_timestep)
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	if (const auto synchronizedAnimationInstance = a_synchronizedClipGenerator->synchronizedScene) {
		if (const auto search = _activeSynchronizedAnimations.find(synchronizedAnimationInstance); search != _activeSynchronizedAnimations.end()) {
			search->second->OnSynchronizedClipPreUpdate(a_synchronizedClipGenerator, a_context, a_timestep);
		}
	}
}

void OpenAnimationReplacer::OnSynchronizedClipPostUpdate(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator, const RE::hkbContext& a_context, float a_timestep)
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	if (const auto synchronizedAnimationInstance = a_synchronizedClipGenerator->synchronizedScene) {
		if (const auto search = _activeSynchronizedAnimations.find(synchronizedAnimationInstance); search != _activeSynchronizedAnimations.end()) {
			search->second->OnSynchronizedClipPostUpdate(a_synchronizedClipGenerator, a_context, a_timestep);
		}
	}
}

void OpenAnimationReplacer::OnSynchronizedClipDeactivate(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator, const RE::hkbContext& a_context)
{
	{
		ReadLocker locker(_activeSynchronizedAnimationsLock);
		if (const auto synchronizedAnimationInstance = a_synchronizedClipGenerator->synchronizedScene) {
			if (const auto search = _activeSynchronizedAnimations.find(synchronizedAnimationInstance); search != _activeSynchronizedAnimations.end()) {
				search->second->OnSynchronizedClipDeactivate(a_synchronizedClipGenerator, a_context);

				return;
			}
		}
	}

	if (const auto scenelessClip = GetActiveScenelessSynchronizedClip(a_synchronizedClipGenerator, a_context)) {
		scenelessClip->OnSynchronizedClipDeactivate(a_synchronizedClipGenerator, a_context);
		RemoveScenelessSynchronizedClip(a_synchronizedClipGenerator);
	}
}

ReplacementTrace* OpenAnimationReplacer::GetTrace(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator) const
{
	if (UI::UIMain::bEvaluatingConditionsForUI) {
		return nullptr;
	}

	// try to get it from the active clip first
	if (const auto activeClip = GetActiveClip(a_clipGenerator)) {
		return &activeClip->trace;
	}

	// if we haven't found the active clip, try to get it from the active synchronized animation instead
	return GetTraceFromSynchronizedScene(a_refr);
}

ReplacementTrace* OpenAnimationReplacer::GetTraceFromSynchronizedScene(RE::TESObjectREFR* a_refr) const
{
	if (const auto activeSynchronizedAnimation = GetActiveSynchronizedAnimationForRefr(a_refr)) {
		return activeSynchronizedAnimation->GetTrace();
	}

	return nullptr;
}

ActiveScenelessSynchronizedClip* OpenAnimationReplacer::GetActiveScenelessSynchronizedClip(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator, [[maybe_unused]] const RE::hkbContext& a_context) const
{
	ReadLocker locker(_activeSynchronizedAnimationsLock);

	if (const auto search = _activeScenelessSynchronizedClips.find(a_synchronizedClipGenerator); search != _activeScenelessSynchronizedClips.end()) {
		return search->second.get();
	}

	return nullptr;
}

ActiveScenelessSynchronizedClip* OpenAnimationReplacer::AddOrGetActiveScenelessSynchronizedClip(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator, [[maybe_unused]] const RE::hkbContext& a_context)
{
	WriteLocker locker(_activeSynchronizedAnimationsLock);

	auto [newClipIt, result] = _activeScenelessSynchronizedClips.try_emplace(a_synchronizedClipGenerator, nullptr);
	if (result) {
		newClipIt->second = std::make_unique<ActiveScenelessSynchronizedClip>(a_synchronizedClipGenerator);
	}

	return newClipIt->second.get();
}

void OpenAnimationReplacer::RemoveScenelessSynchronizedClip(RE::BSSynchronizedClipGenerator* a_synchronizedClipGenerator)
{
	WriteLocker locker(_activeSynchronizedAnimationsLock);

	_activeScenelessSynchronizedClips.erase(a_synchronizedClipGenerator);
}

ActiveAnimationPreview* OpenAnimationReplacer::GetActiveAnimationPreview(RE::hkbBehaviorGraph* a_behaviorGraph) const
{
	ReadLocker locker(_activeAnimationPreviewsLock);

	if (const auto search = _activeAnimationPreviews.find(a_behaviorGraph); search != _activeAnimationPreviews.end()) {
		return search->second.get();
	}

	return nullptr;
}

void OpenAnimationReplacer::AddActiveAnimationPreview(RE::hkbBehaviorGraph* a_behaviorGraph, const ReplacementAnimation* a_replacementAnimation, std::string_view a_syncAnimationPrefix, Variant* a_variant)
{
	WriteLocker locker(_activeAnimationPreviewsLock);

	_activeAnimationPreviews[a_behaviorGraph] = std::make_unique<ActiveAnimationPreview>(a_behaviorGraph, a_replacementAnimation, a_syncAnimationPrefix, a_variant);
}

void OpenAnimationReplacer::RemoveActiveAnimationPreview(RE::hkbBehaviorGraph* a_behaviorGraph)
{
	WriteLocker locker(_activeAnimationPreviewsLock);

	_activeAnimationPreviews.erase(a_behaviorGraph);
}

bool OpenAnimationReplacer::IsOriginalAnimationInterruptible(RE::hkbCharacter* a_character, uint16_t a_originalIndex) const
{
	if (a_originalIndex != static_cast<uint16_t>(-1) && a_character) {
		if (const auto stringData = Utils::GetStringDataFromHkbCharacter(a_character)) {
			if (const auto replacerProjectData = GetReplacerProjectData(stringData)) {
				if (const auto animationReplacements = replacerProjectData->GetAnimationReplacements(a_originalIndex)) {
					return animationReplacements->IsOriginalInterruptible();
				}
			}
		}
	}

	return false;
}

bool OpenAnimationReplacer::ShouldOriginalAnimationReplaceOnEcho(RE::hkbCharacter* a_character, uint16_t a_originalIndex) const
{
	if (a_originalIndex != static_cast<uint16_t>(-1) && a_character) {
		if (const auto stringData = Utils::GetStringDataFromHkbCharacter(a_character)) {
			if (const auto replacerProjectData = GetReplacerProjectData(stringData)) {
				if (const auto animationReplacements = replacerProjectData->GetAnimationReplacements(a_originalIndex)) {
					return animationReplacements->ShouldOriginalReplaceOnEcho();
				}
			}
		}
	}

	return false;
}

void OpenAnimationReplacer::CreateReplacerMods()
{
	logger::info("Creating replacer mods...");

	// parse the meshes directory for all the mods/submods, create objects
	Locker parseLocker(_parseLock);

	auto startTime = std::chrono::high_resolution_clock::now();
	Parsing::ResetTimingStats();

	if (!AreFactoriesInitialized()) {
		InitFactories();
	}

	constexpr auto meshesPath = "data\\meshes\\"sv;
	/*const auto currentPath = std::filesystem::current_path();
	const auto meshesPath = "\\\\?\\" + currentPath.string() + "\\data\\meshes\\";*/

	Parsing::ParseResults parseResults;
	logger::info("Parsing data\\meshes for replacer mods...");
	Parsing::ParseDirectory(std::filesystem::directory_entry(meshesPath), parseResults);
	logger::info("Finished parsing data\\meshes for replacer mods...");

	auto endOfParsingTime = std::chrono::high_resolution_clock::now();

	if (parseResults.modParseResultFutures.empty() && parseResults.legacyParseResultFutures.empty()) {
		logger::info("No replacer mods found.");
		Parsing::LogTimingStats();
		return;
	}

	// add all parsed mods
	logger::info("Adding parsed replacer mods...");
	for (auto& future : parseResults.modParseResultFutures) {
		auto modParseResult = future.get();
		AddModParseResult(modParseResult);
	}
	logger::info("Added parsed replacer mods.");

	auto endOfModsTime = std::chrono::high_resolution_clock::now();

	// add all parsed legacy mods
	logger::info("Adding parsed legacy replacer mods...");
	for (auto& future : parseResults.legacyParseResultFutures) {
		if (auto subModParseResult = future.get(); subModParseResult.bSuccess) {
			auto replacerMod = GetOrCreateLegacyReplacerMod();
			AddSubModParseResult(replacerMod, subModParseResult);
		}
	}
	logger::info("Added parsed legacy replacer mods.");

	auto endOfLegacyModsTime = std::chrono::high_resolution_clock::now();

	auto& detectedProblems = DetectedProblems::GetSingleton();
	detectedProblems.CheckForSubModsSharingPriority();
	detectedProblems.CheckForSubModsWithInvalidEntries();

	auto endTime = std::chrono::high_resolution_clock::now();

	logger::info("Time spent creating replacer mods:");
	logger::info("  Parsing: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endOfParsingTime - startTime).count());
	logger::info("  Adding mods: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endOfModsTime - endOfParsingTime).count());
	logger::info("  Adding legacy mods: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endOfLegacyModsTime - endOfModsTime).count());
	logger::info("  Checking for problems: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endTime - endOfLegacyModsTime).count());
	logger::info("  Total: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime).count());
	Parsing::LogTimingStats();
}

void OpenAnimationReplacer::CreateReplacementAnimations([[maybe_unused]] const char* a_path, RE::hkbCharacterStringData* a_stringData, RE::BShkbHkxDB::ProjectDBData* a_projectDBData)
{
	if (!a_stringData || HasProcessedData(a_stringData) || a_stringData->animationNames.empty()) {
		return;
	}

	logger::info("Creating replacement animations for {}...", a_path);
	auto startTime = std::chrono::high_resolution_clock::now();

	/*const auto currentPath = std::filesystem::current_path();
	const auto meshesPath = "\\\\?\\" + currentPath.string() + "\\data\\meshes\\";*/
	constexpr auto meshesPath = "data\\meshes\\"sv;
	const auto projectPath = std::filesystem::path(meshesPath) / a_path;

	Locker parseLocker(_animationCreationLock);

	// create replacer project data and replacer animations
	ReplacerProjectData* projectData = nullptr;

	const auto& animationBundleNames = a_stringData->animationNames;

	ReadLocker locker(_animationPathToSubModsLock);

	std::unordered_set<SubMod*> subModsToUpdate{};

	const auto numOriginalAnims = a_stringData->animationNames.size();

	for (auto i = 0; i < numOriginalAnims; ++i) {
		const auto& originalAnimation = animationBundleNames[i];

		// normalize the path to handle ".." in shared killmove paths etc.
		const auto originalAnimationPath = (projectPath / originalAnimation.data()).lexically_normal();
		const auto originalAnimationPathString = originalAnimationPath.string();

		const auto& search = _animationPathToSubModsMap.find(Utils::ToLower(originalAnimationPathString));
		if (search != _animationPathToSubModsMap.end()) {
			if (!projectData) {
				projectData = GetOrAddReplacerProjectData(a_stringData, a_projectDBData);
			}

			for (const auto& subMod : search->second) {
				subMod->AddReplacementAnimation(originalAnimationPathString, static_cast<uint16_t>(i), projectData, a_stringData);
				subModsToUpdate.emplace(subMod);
			}
		}
	}

	auto endOfParsingTime = std::chrono::high_resolution_clock::now();

	for (auto& subMod : subModsToUpdate) {
		subMod->LoadReplacementAnimationDatas();
		subMod->HandleDeprecatedSettings();
		subMod->UpdateAnimations();
	}

	auto endOfUpdatingTime = std::chrono::high_resolution_clock::now();

	MarkDataAsProcessed(a_stringData);

	if (projectData && !projectData->replacementIndexToOriginalIndexMap.empty()) {
		SetSynchronizedClipsIDOffset(a_stringData, static_cast<uint16_t>(a_stringData->animationNames.size()));

		InitializeReplacementAnimations(a_stringData);

		if (Settings::bFilterOutDuplicateAnimations) {
			logger::info("Filtered out {} duplicate animations in project {}", projectData->GetFilteredDuplicateCount(), projectData->stringData->name.data());
		}
	}

	auto endTime = std::chrono::high_resolution_clock::now();
	logger::info("Time spent creating replacement animations for {}:", a_path);
	logger::info("  Parsing: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endOfParsingTime - startTime).count());
	logger::info("  Updating animations in submods: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endOfUpdatingTime - endOfParsingTime).count());
	logger::info("  Initializing replacment animations: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endTime - endOfUpdatingTime).count());
	logger::info("  Total: {}ms", std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime).count());
}

void OpenAnimationReplacer::CacheAnimationPathSubMod(std::string_view a_path, SubMod* a_subMod)
{
	WriteLocker locker(_animationPathToSubModsLock);

	auto& entry = _animationPathToSubModsMap[Utils::ToLower(a_path)];
	entry.emplace(a_subMod);
}

void OpenAnimationReplacer::CacheAnimationPathSubMods(const std::vector<std::string>& a_paths, SubMod* a_subMod)
{
	Parsing::ScopedTimer timer(Parsing::TimingBucket::kCacheAnimationPathSubMods);

	WriteLocker locker(_animationPathToSubModsLock);

	for (const auto& path : a_paths) {
		auto& entry = _animationPathToSubModsMap[Utils::ToLower(path)];
		entry.emplace(a_subMod);
	}
}

ReplacerProjectData* OpenAnimationReplacer::GetReplacerProjectData(RE::hkbCharacterStringData* a_stringData) const
{
	ReadLocker locker(_dataLock);

	if (const auto search = _replacerProjectDatas.find(a_stringData); search != _replacerProjectDatas.end()) {
		return search->second.get();
	}

	return nullptr;
}

ReplacerProjectData* OpenAnimationReplacer::GetOrAddReplacerProjectData(RE::hkbCharacterStringData* a_stringData, RE::BShkbHkxDB::ProjectDBData* a_projectDBData)
{
	if (const auto replacerProjectData = GetReplacerProjectData(a_stringData)) {
		return replacerProjectData;
	}

	WriteLocker locker(_dataLock);

	auto [it, bSuccess] = _replacerProjectDatas.emplace(a_stringData, std::make_unique<ReplacerProjectData>(a_stringData, a_projectDBData));
	return it->second.get();
}

void OpenAnimationReplacer::ForEachReplacerProjectData(const std::function<void(RE::hkbCharacterStringData*, ReplacerProjectData*)>& a_func) const
{
	ReadLocker locker(_dataLock);

	for (auto& [stringData, replacerProjectData] : _replacerProjectDatas) {
		a_func(stringData, replacerProjectData.get());
	}
}

void OpenAnimationReplacer::ForEachReplacerMod(const std::function<void(ReplacerMod*)>& a_func) const
{
	ReadLocker locker(_modLock);

	for (const auto& replacerMod : _replacerMods | std::views::values) {
		a_func(replacerMod.get());
	}

	if (_legacyReplacerMod) {
		a_func(_legacyReplacerMod.get());
	}
}

void OpenAnimationReplacer::ForEachSortedReplacerMod(const std::function<void(ReplacerMod*)>& a_func) const
{
	ReadLocker locker(_modLock);

	std::vector<ReplacerMod*> sortedValues;
	sortedValues.reserve(_replacerMods.size());
	for (const auto& replacerMod : _replacerMods | std::views::values) {
		sortedValues.emplace_back(replacerMod.get());
	}

	std::ranges::sort(sortedValues, [](const ReplacerMod* a_lhs, const ReplacerMod* a_rhs) {
		return a_lhs->GetName() < a_rhs->GetName();
	});

	for (const auto& replacerMod : sortedValues) {
		a_func(replacerMod);
	}

	if (_legacyReplacerMod) {
		a_func(_legacyReplacerMod.get());
	}
}

void OpenAnimationReplacer::SetSynchronizedClipsIDOffset(RE::hkbCharacterStringData* a_stringData, uint16_t a_offset)
{
	if (const auto search = _replacerProjectDatas.find(a_stringData); search != _replacerProjectDatas.end()) {
		const auto& replacerProjectData = search->second;
		replacerProjectData->synchronizedClipIDOffset = a_offset;
	}
}

uint16_t OpenAnimationReplacer::GetSynchronizedClipsIDOffset(RE::hkbCharacterStringData* a_stringData) const
{
	if (const auto search = _replacerProjectDatas.find(a_stringData); search != _replacerProjectDatas.end()) {
		auto& replacerProjectData = search->second;
		return replacerProjectData->synchronizedClipIDOffset;
	}

	return 0;
}

uint16_t OpenAnimationReplacer::GetSynchronizedClipsIDOffset(RE::hkbCharacter* a_character) const
{
	if (const auto stringData = Utils::GetStringDataFromHkbCharacter(a_character)) {
		return GetSynchronizedClipsIDOffset(stringData);
	}

	return 0;
}

void OpenAnimationReplacer::MarkSynchronizedReplacementAnimations(RE::hkbCharacterStringData* a_stringData, RE::hkbBehaviorGraph* a_rootBehavior)
{
	if (const auto search = _replacerProjectDatas.find(a_stringData); search != _replacerProjectDatas.end()) {
		auto& replacerProjectData = search->second;
		replacerProjectData->MarkSynchronizedReplacementAnimations(a_rootBehavior);
	}
}

// the loading functions don't actually need a real clip generator, just access two member variables
struct DummyClipGenerator
{
	uint64_t pad00;
	uint64_t pad08;
	uint64_t pad10;
	uint64_t pad18;
	uint64_t pad20;
	uint64_t pad28;
	uint64_t userData = 0;
	uint64_t pad38;
	uint64_t pad40;
	uint64_t pad48;
	uint64_t pad50;
	uint64_t pad58;
	uint64_t pad60;
	uint64_t pad68;
	uint16_t animationBindingIndex = 0;
};

void OpenAnimationReplacer::LoadAnimation(RE::hkbCharacter* a_character, uint16_t a_animationIndex)
{
	DummyClipGenerator dummyClipGenerator{};
	dummyClipGenerator.animationBindingIndex = a_animationIndex;

	const auto clipGenerator = reinterpret_cast<RE::hkbClipGenerator*>(&dummyClipGenerator);

	RE::AnimationFileManagerSingleton::GetSingleton()->Queue(*reinterpret_cast<RE::hkbContext*>(&a_character), clipGenerator, nullptr);
	//RE::AnimationFileManagerSingleton::GetSingleton()->Load(*reinterpret_cast<RE::hkbContext*>(&a_character), clipGenerator, nullptr);
	//RE::AnimationFileManagerSingleton::GetSingleton()->Unk_04(*reinterpret_cast<RE::hkbContext*>(&a_character), a_animationIndex);
	//RE::AnimationFileManagerSingleton::GetSingleton()->Unk_05(*reinterpret_cast<RE::hkbContext*>(&a_character), a_animationIndex);
}

void OpenAnimationReplacer::UnloadAnimation(RE::hkbCharacter* a_character, uint16_t a_animationIndex)
{
	DummyClipGenerator dummyClipGenerator{};
	const auto clipGenerator = reinterpret_cast<RE::hkbClipGenerator*>(&dummyClipGenerator);

	dummyClipGenerator.animationBindingIndex = a_animationIndex;

	RE::AnimationFileManagerSingleton::GetSingleton()->Unload(*reinterpret_cast<RE::hkbContext*>(&a_character), clipGenerator, nullptr);
}

void OpenAnimationReplacer::InitFactories()
{
	using namespace Conditions;
	using namespace Functions;

	Locker locker(_factoriesLock);

	if (_bFactoriesInitialized) {
		return;
	}

	logger::info("Initializing condition and function factories...");

	// Init core condition factories
	_conditionFactories.emplace("IsForm", []() { return std::make_unique<IsFormCondition>(); });
	_conditionFactories.emplace("OR", []() { return std::make_unique<ORCondition>(); });
	_conditionFactories.emplace("AND", []() { return std::make_unique<ANDCondition>(); });
	_conditionFactories.emplace("IsEquipped", []() { return std::make_unique<IsEquippedCondition>(); });
	_conditionFactories.emplace("IsEquippedType", []() { return std::make_unique<IsEquippedTypeCondition>(); });
	_conditionFactories.emplace("IsEquippedHasKeyword", []() { return std::make_unique<IsEquippedHasKeywordCondition>(); });
	_conditionFactories.emplace("IsEquippedPower", []() { return std::make_unique<IsEquippedPowerCondition>(); });
	_conditionFactories.emplace("IsWorn", []() { return std::make_unique<IsWornCondition>(); });
	_conditionFactories.emplace("IsWornHasKeyword", []() { return std::make_unique<IsWornHasKeywordCondition>(); });
	_conditionFactories.emplace("IsFemale", []() { return std::make_unique<IsFemaleCondition>(); });
	_conditionFactories.emplace("IsChild", []() { return std::make_unique<IsChildCondition>(); });
	_conditionFactories.emplace("IsPlayerTeammate", []() { return std::make_unique<IsPlayerTeammateCondition>(); });
	_conditionFactories.emplace("IsInInterior", []() { return std::make_unique<IsInInteriorCondition>(); });
	_conditionFactories.emplace("IsInFaction", []() { return std::make_unique<IsInFactionCondition>(); });
	_conditionFactories.emplace("HasKeyword", []() { return std::make_unique<HasKeywordCondition>(); });
	_conditionFactories.emplace("HasMagicEffect", []() { return std::make_unique<HasMagicEffectCondition>(); });
	_conditionFactories.emplace("HasMagicEffectWithKeyword", []() { return std::make_unique<HasMagicEffectWithKeywordCondition>(); });
	_conditionFactories.emplace("HasPerk", []() { return std::make_unique<HasPerkCondition>(); });
	_conditionFactories.emplace("HasSpell", []() { return std::make_unique<HasSpellCondition>(); });
	_conditionFactories.emplace("CompareValues", []() { return std::make_unique<CompareValues>(); });
	_conditionFactories.emplace("Level", []() { return std::make_unique<LevelCondition>(); });
	_conditionFactories.emplace("IsActorBase", []() { return std::make_unique<IsActorBaseCondition>(); });
	_conditionFactories.emplace("IsRace", []() { return std::make_unique<IsRaceCondition>(); });
	_conditionFactories.emplace("CurrentWeather", []() { return std::make_unique<CurrentWeatherCondition>(); });
	_conditionFactories.emplace("CurrentGameTime", []() { return std::make_unique<CurrentGameTimeCondition>(); });
	_conditionFactories.emplace("Random", []() { return std::make_unique<RandomCondition>(); });
	_conditionFactories.emplace("IsUnique", []() { return std::make_unique<IsUniqueCondition>(); });
	_conditionFactories.emplace("IsClass", []() { return std::make_unique<IsClassCondition>(); });
	_conditionFactories.emplace("IsCombatStyle", []() { return std::make_unique<IsCombatStyleCondition>(); });
	_conditionFactories.emplace("IsVoiceType", []() { return std::make_unique<IsVoiceTypeCondition>(); });
	_conditionFactories.emplace("IsAttacking", []() { return std::make_unique<IsAttackingCondition>(); });
	_conditionFactories.emplace("IsRunning", []() { return std::make_unique<IsRunningCondition>(); });
	_conditionFactories.emplace("IsSneaking", []() { return std::make_unique<IsSneakingCondition>(); });
	_conditionFactories.emplace("IsSprinting", []() { return std::make_unique<IsSprintingCondition>(); });
	_conditionFactories.emplace("IsInAir", []() { return std::make_unique<IsInAirCondition>(); });
	_conditionFactories.emplace("IsInCombat", []() { return std::make_unique<IsInCombatCondition>(); });
	_conditionFactories.emplace("IsWeaponDrawn", []() { return std::make_unique<IsWeaponDrawnCondition>(); });
	_conditionFactories.emplace("IsInLocation", []() { return std::make_unique<IsInLocationCondition>(); });
	_conditionFactories.emplace("HasRefType", []() { return std::make_unique<HasRefTypeCondition>(); });
	_conditionFactories.emplace("IsParentCell", []() { return std::make_unique<IsParentCellCondition>(); });
	_conditionFactories.emplace("IsWorldSpace", []() { return std::make_unique<IsWorldSpaceCondition>(); });
	_conditionFactories.emplace("FactionRank", []() { return std::make_unique<FactionRankCondition>(); });
	_conditionFactories.emplace("IsMovementDirection", []() { return std::make_unique<IsMovementDirectionCondition>(); });
	// ==== END OF LEGACY CONDITIONS ====
	_conditionFactories.emplace("IsEquippedShout", []() { return std::make_unique<IsEquippedShoutCondition>(); });
	_conditionFactories.emplace("HasGraphVariable", []() { return std::make_unique<HasGraphVariableCondition>(); });
	_conditionFactories.emplace("SubmergeLevel", []() { return std::make_unique<SubmergeLevelCondition>(); });
	_conditionFactories.emplace("IsReplacerEnabled", []() { return std::make_unique<IsReplacerEnabledCondition>(); });
	_conditionFactories.emplace("IsCurrentPackage", []() { return std::make_unique<IsCurrentPackageCondition>(); });
	_conditionFactories.emplace("IsWornInSlotHasKeyword", []() { return std::make_unique<IsWornInSlotHasKeywordCondition>(); });
	_conditionFactories.emplace("Scale", []() { return std::make_unique<ScaleCondition>(); });
	_conditionFactories.emplace("Height", []() { return std::make_unique<HeightCondition>(); });
	_conditionFactories.emplace("Weight", []() { return std::make_unique<WeightCondition>(); });
	_conditionFactories.emplace("MovementSpeed", []() { return std::make_unique<MovementSpeedCondition>(); });
	_conditionFactories.emplace("CurrentMovementSpeed", []() { return std::make_unique<CurrentMovementSpeedCondition>(); });
	_conditionFactories.emplace("WindSpeed", []() { return std::make_unique<WindSpeedCondition>(); });
	_conditionFactories.emplace("WindAngleDifference", []() { return std::make_unique<WindAngleDifferenceCondition>(); });
	_conditionFactories.emplace("CrimeGold", []() { return std::make_unique<CrimeGoldCondition>(); });
	_conditionFactories.emplace("IsBlocking", []() { return std::make_unique<IsBlockingCondition>(); });
	_conditionFactories.emplace("IsCombatState", []() { return std::make_unique<IsCombatStateCondition>(); });
	_conditionFactories.emplace("InventoryCount", []() { return std::make_unique<InventoryCountCondition>(); });
	_conditionFactories.emplace("FallDistance", []() { return std::make_unique<FallDistanceCondition>(); });
	_conditionFactories.emplace("FallDamage", []() { return std::make_unique<FallDamageCondition>(); });
	_conditionFactories.emplace("CurrentPackageType", []() { return std::make_unique<CurrentPackageTypeCondition>(); });
	_conditionFactories.emplace("IsOnMount", []() { return std::make_unique<IsOnMountCondition>(); });
	_conditionFactories.emplace("IsRiding", []() { return std::make_unique<IsRidingCondition>(); });
	_conditionFactories.emplace("IsRidingHasKeyword", []() { return std::make_unique<IsRidingHasKeywordCondition>(); });
	_conditionFactories.emplace("IsBeingRidden", []() { return std::make_unique<IsBeingRiddenCondition>(); });
	_conditionFactories.emplace("IsBeingRiddenBy", []() { return std::make_unique<IsBeingRiddenByCondition>(); });
	_conditionFactories.emplace("CurrentFurniture", []() { return std::make_unique<CurrentFurnitureCondition>(); });
	_conditionFactories.emplace("CurrentFurnitureHasKeyword", []() { return std::make_unique<CurrentFurnitureHasKeywordCondition>(); });
	_conditionFactories.emplace("HasTarget", []() { return std::make_unique<HasTargetCondition>(); });
	_conditionFactories.emplace("CurrentTargetDistance", []() { return std::make_unique<CurrentTargetDistanceCondition>(); });
	_conditionFactories.emplace("CurrentTargetRelationship", []() { return std::make_unique<CurrentTargetRelationshipCondition>(); });
	_conditionFactories.emplace("EquippedObjectWeight", []() { return std::make_unique<EquippedObjectWeightCondition>(); });
	_conditionFactories.emplace("CurrentCastingType", []() { return std::make_unique<CurrentCastingTypeCondition>(); });
	_conditionFactories.emplace("CurrentDeliveryType", []() { return std::make_unique<CurrentDeliveryTypeCondition>(); });
	_conditionFactories.emplace("IsQuestStageDone", []() { return std::make_unique<IsQuestStageDoneCondition>(); });
	_conditionFactories.emplace("CurrentWeatherHasFlag", []() { return std::make_unique<CurrentWeatherHasFlagCondition>(); });
	_conditionFactories.emplace("InventoryCountHasKeyword", []() { return std::make_unique<InventoryCountHasKeywordCondition>(); });
	_conditionFactories.emplace("CurrentTargetRelativeAngle", []() { return std::make_unique<CurrentTargetRelativeAngleCondition>(); });
	_conditionFactories.emplace("CurrentTargetLineOfSight", []() { return std::make_unique<CurrentTargetLineOfSightCondition>(); });
	_conditionFactories.emplace("CurrentRotationSpeed", []() { return std::make_unique<CurrentRotationSpeedCondition>(); });
	_conditionFactories.emplace("IsTalking", []() { return std::make_unique<IsTalkingCondition>(); });
	_conditionFactories.emplace("IsGreetingPlayer", []() { return std::make_unique<IsGreetingPlayerCondition>(); });
	_conditionFactories.emplace("IsInScene", []() { return std::make_unique<IsInSceneCondition>(); });
	_conditionFactories.emplace("IsInSpecifiedScene", []() { return std::make_unique<IsInSpecifiedSceneCondition>(); });
	_conditionFactories.emplace("IsScenePlaying", []() { return std::make_unique<IsScenePlayingCondition>(); });
	_conditionFactories.emplace("IsDoingFavor", []() { return std::make_unique<IsDoingFavorCondition>(); });
	_conditionFactories.emplace("AttackState", []() { return std::make_unique<AttackStateCondition>(); });
	_conditionFactories.emplace("IsMenuOpen", []() { return std::make_unique<IsMenuOpenCondition>(); });
	_conditionFactories.emplace("TARGET", []() { return std::make_unique<TARGETCondition>(); });
	_conditionFactories.emplace("PLAYER", []() { return std::make_unique<PLAYERCondition>(); });
	_conditionFactories.emplace("LightLevel", []() { return std::make_unique<LightLevelCondition>(); });
	_conditionFactories.emplace("LocationHasKeyword", []() { return std::make_unique<LocationHasKeywordCondition>(); });
	_conditionFactories.emplace("LifeState", []() { return std::make_unique<LifeStateCondition>(); });
	_conditionFactories.emplace("SitSleepState", []() { return std::make_unique<SitSleepStateCondition>(); });
	_conditionFactories.emplace("XOR", []() { return std::make_unique<XORCondition>(); });
	_conditionFactories.emplace("PRESET", []() { return std::make_unique<PRESETCondition>(); });
	_conditionFactories.emplace("MOUNT", []() { return std::make_unique<MOUNTCondition>(); });
	_conditionFactories.emplace("IsAttackTypeKeyword", []() { return std::make_unique<IsAttackTypeKeywordCondition>(); });
	_conditionFactories.emplace("IsAttackTypeFlag", []() { return std::make_unique<IsAttackTypeFlagCondition>(); });
	_conditionFactories.emplace("MovementSurfaceAngle", []() { return std::make_unique<MovementSurfaceAngleCondition>(); });
	_conditionFactories.emplace("LocationCleared", []() { return std::make_unique<LocationClearedCondition>(); });
	_conditionFactories.emplace("IsSummoned", []() { return std::make_unique<IsSummonedCondition>(); });
	_conditionFactories.emplace("IsEquippedHasEnchantment", []() { return std::make_unique<IsEquippedHasEnchantmentCondition>(); });
	_conditionFactories.emplace("IsEquippedHasEnchantmentWithKeyword", []() { return std::make_unique<IsEquippedHasEnchantmentWithKeywordCondition>(); });
	_conditionFactories.emplace("IsOnStairs", []() { return std::make_unique<IsOnStairsCondition>(); });
	_conditionFactories.emplace("SurfaceMaterial", []() { return std::make_unique<SurfaceMaterialCondition>(); });
	_conditionFactories.emplace("IsOverEncumbered", []() { return std::make_unique<IsOverEncumberedCondition>(); });
	_conditionFactories.emplace("IsTrespassing", []() { return std::make_unique<IsTrespassingCondition>(); });
	_conditionFactories.emplace("IsGuard", []() { return std::make_unique<IsGuardCondition>(); });
	_conditionFactories.emplace("IsCrimeSearching", []() { return std::make_unique<IsCrimeSearchingCondition>(); });
	_conditionFactories.emplace("IsCombatSearching", []() { return std::make_unique<IsCombatSearchingCondition>(); });
	_conditionFactories.emplace("IdleTime", []() { return std::make_unique<IdleTimeCondition>(); });
	_conditionFactories.emplace("IsAboveWater", []() { return std::make_unique<IsAboveWaterCondition>(); });
	_conditionFactories.emplace("MagicEffectElapsedTime", []() { return std::make_unique<MagicEffectElapsedTimeCondition>(); });
	_conditionFactories.emplace("IsWornInSlot", []() { return std::make_unique<IsWornInSlotCondition>(); });
	_conditionFactories.emplace("InventoryWeight", []() { return std::make_unique<InventoryWeightCondition>(); });
	_conditionFactories.emplace("IsGhost", []() { return std::make_unique<IsGhostCondition>(); });
	_conditionFactories.emplace("IsSwimming", []() { return std::make_unique<IsSwimmingCondition>(); });
	_conditionFactories.emplace("IsStaggered", []() { return std::make_unique<IsStaggeredCondition>(); });
	_conditionFactories.emplace("CastingSpell", []() { return std::make_unique<CastingSpellCondition>(); });
	_conditionFactories.emplace("HasBoundWeaponEquipped", []() { return std::make_unique<HasBoundWeaponEquippedCondition>(); });

	// Hidden factories - not visible for selection in the UI, used for mapping legacy names to new conditions etc
	_hiddenConditionFactories.emplace("IsEquippedRight", []() { return std::make_unique<IsEquippedCondition>(false); });
	_hiddenConditionFactories.emplace("IsEquippedLeft", []() { return std::make_unique<IsEquippedCondition>(true); });
	_hiddenConditionFactories.emplace("IsEquippedRightType", []() { return std::make_unique<IsEquippedTypeCondition>(false); });
	_hiddenConditionFactories.emplace("IsEquippedLeftType", []() { return std::make_unique<IsEquippedTypeCondition>(true); });
	_hiddenConditionFactories.emplace("IsEquippedRightHasKeyword", []() { return std::make_unique<IsEquippedHasKeywordCondition>(false); });
	_hiddenConditionFactories.emplace("IsEquippedLeftHasKeyword", []() { return std::make_unique<IsEquippedHasKeywordCondition>(true); });
	_hiddenConditionFactories.emplace("ValueEqualTo", []() { return std::make_unique<CompareValues>(ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("ValueLessThan", []() { return std::make_unique<CompareValues>(ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsActorValueEqualTo", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kActorValue, ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("IsActorValueLessThan", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kActorValue, ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsActorValueBaseEqualTo", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kBase, ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("IsActorValueBaseLessThan", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kBase, ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsActorValueMaxEqualTo", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kMax, ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("IsActorValueMaxLessThan", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kMax, ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsActorValuePercentageEqualTo", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kPercentage, ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("IsActorValuePercentageLessThan", []() { return std::make_unique<CompareValues>(Components::ActorValueType::kPercentage, ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsFactionRankEqualTo", []() { return std::make_unique<FactionRankCondition>(ComparisonOperator::kEqual); });
	_hiddenConditionFactories.emplace("IsFactionRankLessThan", []() { return std::make_unique<FactionRankCondition>(ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("IsLevelLessThan", []() { return std::make_unique<LevelCondition>(ComparisonOperator::kLess); });
	_hiddenConditionFactories.emplace("CurrentGameTimeLessThan", []() { return std::make_unique<CurrentGameTimeCondition>(ComparisonOperator::kLess); });
	// deprecated conditions
	_hiddenConditionFactories.emplace("CurrentTarget", []() { return std::make_unique<DeprecatedCondition>("CurrentTarget - Use TARGET multi condition with IsForm/IsActorBase instead."); });
	_hiddenConditionFactories.emplace("CurrentTargetHasKeyword", []() { return std::make_unique<DeprecatedCondition>("CurrentTargetHasKeyword - Use TARGET multi condition with HasKeyword instead."); });
	_hiddenConditionFactories.emplace("CurrentTargetFactionRank", []() { return std::make_unique<DeprecatedCondition>("CurrentTargetFactionRank - Use TARGET multi condition with FactionRank instead."); });

	for (auto& [name, factory] : _customConditionFactories) {
		_conditionFactories.emplace(name, [&]() { return std::unique_ptr<ICondition>(factory()); });
	}

	// Init core function factories
	_functionFactories.emplace("CONDITION", []() { return std::make_unique<CONDITIONFunction>(); });
	_functionFactories.emplace("RANDOM", []() { return std::make_unique<RANDOMFunction>(); });
	_functionFactories.emplace("ONE", []() { return std::make_unique<ONEFunction>(); });
	_functionFactories.emplace("PlaySound", []() { return std::make_unique<PlaySoundFunction>(); });
	_functionFactories.emplace("ModActorValue", []() { return std::make_unique<ModActorValueFunction>(); });
	_functionFactories.emplace("SetGraphVariable", []() { return std::make_unique<SetGraphVariableFunction>(); });
	_functionFactories.emplace("SendAnimEvent", []() { return std::make_unique<SendAnimEventFunction>(); });
	_functionFactories.emplace("CastSpell", []() { return std::make_unique<CastSpellFunction>(); });
	_functionFactories.emplace("DispelSpell", []() { return std::make_unique<DispelSpellFunction>(); });
	_functionFactories.emplace("SpawnParticle", []() { return std::make_unique<SpawnParticleFunction>(); });
	_functionFactories.emplace("UnequipSlot", []() { return std::make_unique<UnequipSlotFunction>(); });
	_functionFactories.emplace("ModifyGraphVariable", []() { return std::make_unique<ModifyGraphVariableFunction>(); });
	_functionFactories.emplace("FILENAME", []() { return std::make_unique<FILENAMEFunction>(); });
	_functionFactories.emplace("SetPlaybackSpeedMultiplier", []() { return std::make_unique<SetPlaybackSpeedMultiplierFunction>(); });

	for (auto& [name, factory] : _customFunctionFactories) {
		_functionFactories.emplace(name, [&]() { return std::unique_ptr<IFunction>(factory()); });
	}

	_bFactoriesInitialized = true;

	logger::info("Condition and function factories initialized.");
}

bool OpenAnimationReplacer::HasConditionFactory(std::string_view a_conditionName) const
{
	return _conditionFactories.contains(a_conditionName.data());
}

bool OpenAnimationReplacer::HasFunctionFactory(std::string_view a_functionName) const
{
	return _functionFactories.contains(a_functionName.data());
}

void OpenAnimationReplacer::ForEachConditionFactory(const std::function<void(std::string_view, std::function<std::unique_ptr<Conditions::ICondition>()>)>& a_func) const
{
	for (auto& [name, factory] : _conditionFactories) {
		a_func(name, factory);
	}
}

void OpenAnimationReplacer::ForEachFunctionFactory(const std::function<void(std::string_view, std::function<std::unique_ptr<Functions::IFunction>()>)>& a_func) const
{
	for (auto& [name, factory] : _functionFactories) {
		a_func(name, factory);
	}
}

std::unique_ptr<Conditions::ICondition> OpenAnimationReplacer::CreateCondition(std::string_view a_conditionName)
{
	if (const auto search = _conditionFactories.find(a_conditionName.data()); search != _conditionFactories.end()) {
		return search->second();
	}

	if (const auto searchHidden = _hiddenConditionFactories.find(a_conditionName.data()); searchHidden != _hiddenConditionFactories.end()) {
		return searchHidden->second();
	}

	return nullptr;
}

std::unique_ptr<Functions::IFunction> OpenAnimationReplacer::CreateFunction(std::string_view a_functionName)
{
	if (const auto search = _functionFactories.find(a_functionName.data()); search != _functionFactories.end()) {
		return search->second();
	}

	return nullptr;
}

bool OpenAnimationReplacer::IsPluginLoaded(std::string_view a_pluginName, REL::Version a_pluginVersion) const
{
	ReadLocker locker(_customLock);

	if (const auto search = _customConditionPlugins.find(a_pluginName.data()); search != _customConditionPlugins.end()) {
		return search->second >= a_pluginVersion;
	}

	if (const auto search = _customFunctionPlugins.find(a_pluginName.data()); search != _customFunctionPlugins.end()) {
		return search->second >= a_pluginVersion;
	}

	return false;
}

REL::Version OpenAnimationReplacer::GetPluginVersion(std::string_view a_pluginName) const
{
	ReadLocker locker(_customLock);

	if (const auto search = _customConditionPlugins.find(a_pluginName.data()); search != _customConditionPlugins.end()) {
		return search->second;
	}

	if (const auto search = _customFunctionPlugins.find(a_pluginName.data()); search != _customFunctionPlugins.end()) {
		return search->second;
	}

	return 0;
}

OAR_API::Conditions::APIResult OpenAnimationReplacer::AddCustomCondition(std::string_view a_pluginName, REL::Version a_pluginVersion, std::string_view a_conditionName, Conditions::ConditionFactory a_conditionFactory)
{
	using Result = OAR_API::Conditions::APIResult;

	const std::string_view pluginName(a_pluginName);
	const std::string_view conditionName(a_conditionName);

	if (pluginName.empty() || conditionName.empty() || !a_conditionFactory) {
		logger::error("AddCustomCondition - invalid arguments");
		return Result::Invalid;
	}

	if (HasConditionFactory(a_conditionName)) {
		logger::error("AddCustomCondition - condition already exists: {}", a_conditionName);
		return Result::AlreadyRegistered;
	}

	// too late, factories already initialized
	if (_bFactoriesInitialized) {
		return Result::Failed;
	}

	WriteLocker locker(_customLock);

	_customConditionPlugins.emplace(a_pluginName, a_pluginVersion);
	_customConditionFactories.emplace(a_conditionName, a_conditionFactory);

	return Result::OK;
}

bool OpenAnimationReplacer::IsCustomCondition(std::string_view a_conditionName) const
{
	ReadLocker locker(_customLock);

	return _customConditionFactories.contains(a_conditionName.data());
}

OAR_API::Functions::APIResult OpenAnimationReplacer::AddCustomFunction(std::string_view a_pluginName, REL::Version a_pluginVersion, std::string_view a_functionName, Functions::FunctionFactory a_functionFactory)
{
	using Result = OAR_API::Functions::APIResult;

	const std::string_view pluginName(a_pluginName);
	const std::string_view functionName(a_functionName);

	if (pluginName.empty() || functionName.empty() || !a_functionFactory) {
		logger::error("AddCustomFunction - invalid arguments");
		return Result::Invalid;
	}

	if (HasFunctionFactory(a_functionName)) {
		logger::error("AddCustomFunction - function already exists: {}", a_functionName);
		return Result::AlreadyRegistered;
	}

	// too late, factories already initialized
	if (_bFactoriesInitialized) {
		return Result::Failed;
	}

	WriteLocker locker(_customLock);

	_customFunctionPlugins.emplace(a_pluginName, a_pluginVersion);
	_customFunctionFactories.emplace(a_functionName, a_functionFactory);

	return Result::OK;
}

bool OpenAnimationReplacer::IsCustomFunction(std::string_view a_functionName) const
{
	ReadLocker locker(_customLock);

	return _customFunctionFactories.contains(a_functionName.data());
}

IStateData* OpenAnimationReplacer::GetConditionStateData(const Conditions::IConditionStateComponent* a_conditionStateComponent, RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator, void* a_parentSubMod)
{
	if (a_refr) {
		switch (a_conditionStateComponent->GetStateDataScope()) {
		case Conditions::StateDataScope::kLocal:
			if (a_clipGenerator) {
				if (const auto activeClip = GetActiveClip(a_clipGenerator)) {
					return activeClip->conditionStateData.AccessStateData({ a_refr->GetHandle(), a_conditionStateComponent->GetParentCondition() }, a_clipGenerator);
				}
			}
			break;
		case Conditions::StateDataScope::kSubMod:
			if (a_parentSubMod) {
				const auto parentSubMod = static_cast<SubMod*>(a_parentSubMod);
				return parentSubMod->conditionStateData.AccessStateData({ a_refr->GetHandle(), a_conditionStateComponent->GetParentCondition() }, a_clipGenerator);
			}
			break;
		case Conditions::StateDataScope::kReplacerMod:
			if (a_parentSubMod) {
				const auto parentSubMod = static_cast<SubMod*>(a_parentSubMod);
				if (const auto parentReplacerMod = parentSubMod->GetParentMod()) {
					return parentReplacerMod->conditionStateData.AccessStateData({ a_refr->GetHandle(), std::string(a_conditionStateComponent->GetParentCondition()->GetName()) }, a_clipGenerator);
				}
			}
			break;
		case Conditions::StateDataScope::kReference:
			return _conditionStateData.AccessStateData({ a_refr->GetHandle(), std::string(a_conditionStateComponent->GetParentCondition()->GetName()) }, a_clipGenerator);
		}
	}

	return nullptr;
}

IStateData* OpenAnimationReplacer::AddConditionStateData(IStateData* a_conditionStateData, const Conditions::IConditionStateComponent* a_conditionStateComponent, RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator, void* a_parentSubMod)
{
	if (a_refr) {
		switch (a_conditionStateComponent->GetStateDataScope()) {
		case Conditions::StateDataScope::kLocal:
			if (a_clipGenerator) {
				if (const auto activeClip = GetActiveClip(a_clipGenerator)) {
					if (const auto stateData = activeClip->conditionStateData.AddStateData({ a_refr->GetHandle(), a_conditionStateComponent->GetParentCondition() }, a_conditionStateData, a_clipGenerator)) {
						activeClip->RegisterStateDataContainer();
						return stateData;
					}
				}
			}
			break;
		case Conditions::StateDataScope::kSubMod:
			if (a_parentSubMod) {
				const auto parentSubMod = static_cast<SubMod*>(a_parentSubMod);
				if (const auto stateData = parentSubMod->conditionStateData.AddStateData({ a_refr->GetHandle(), a_conditionStateComponent->GetParentCondition() }, a_conditionStateData, a_clipGenerator)) {
					parentSubMod->RegisterStateDataContainer();
					return stateData;
				}
			}
			break;
		case Conditions::StateDataScope::kReplacerMod:
			if (a_parentSubMod) {
				const auto parentSubMod = static_cast<SubMod*>(a_parentSubMod);
				if (const auto parentReplacerMod = parentSubMod->GetParentMod()) {
					if (const auto stateData = parentReplacerMod->conditionStateData.AddStateData({ a_refr->GetHandle(), std::string(a_conditionStateComponent->GetParentCondition()->GetName()) }, a_conditionStateData, a_clipGenerator)) {
						parentReplacerMod->RegisterStateDataContainer();
						return stateData;
					}
				}
			}
			break;
		case Conditions::StateDataScope::kReference:
			if (const auto stateData = _conditionStateData.AddStateData({ a_refr->GetHandle(), std::string(a_conditionStateComponent->GetParentCondition()->GetName()) }, a_conditionStateData, a_clipGenerator)) {
				RegisterStateDataContainer();
				return stateData;
			}
		}
	}

	return nullptr;
}

VariantStateData* OpenAnimationReplacer::GetVariantStateData(RE::TESObjectREFR* a_refr, const Variants* a_variants, ActiveClip* a_activeClip) const
{
	const auto refHandle = a_refr->GetHandle();
	return static_cast<VariantStateData*>(a_variants->GetParentSubMod()->GetParentMod()->variantStateData.AccessStateData(refHandle, a_activeClip->GetClipGenerator(), a_variants));
}

VariantStateData* OpenAnimationReplacer::AddVariantStateData(VariantStateData* a_variantStateData, RE::TESObjectREFR* a_refr, const Variants* a_variants, ActiveClip* a_activeClip)
{
	const auto refHandle = a_refr->GetHandle();
	if (const auto replacerMod = a_variants->GetParentSubMod()->GetParentMod()) {
		if (const auto stateData = replacerMod->variantStateData.AddStateData(refHandle, a_variantStateData, a_activeClip->GetClipGenerator(), a_variants)) {
			replacerMod->RegisterStateDataContainer();
			return static_cast<VariantStateData*>(stateData);
		}
	}

	return nullptr;
}

void OpenAnimationReplacer::ClearConditionStateDataForRefr(RE::TESObjectREFR* a_refr)
{
	WriteLocker locker(_stateDataLock);

	for (auto it = _registeredStateDatas.begin(); it != _registeredStateDatas.end();) {
		const auto registeredStateDataContainer = *it;
		if (!registeredStateDataContainer->StateDataClearRefrData(a_refr->GetHandle())) {
			it = _registeredStateDatas.erase(it);
		} else {
			++it;
		}
	}
}

void OpenAnimationReplacer::ClearAllConditionStateData()
{
	WriteLocker locker(_stateDataLock);

	for (const auto& registeredStateData : _registeredStateDatas) {
		registeredStateData->StateDataClearData();
	}

	_registeredStateDatas.clear();
}

void OpenAnimationReplacer::LoadKeywords() const
{
	kywd_weapTypeWarhammer = RE::TESForm::LookupByID<RE::BGSKeyword>(0x6D930);
	kywd_weapTypeBattleaxe = RE::TESForm::LookupByID<RE::BGSKeyword>(0x6D932);
	bKeywordsLoaded = true;
}

void OpenAnimationReplacer::RunJobs()
{
	WriteLocker locker(_jobsLock);

	for (const auto& job : _jobs) {
		job->Run();
	}

	_jobs.clear();

	// we have none of the following right now so skip this
	//for (auto it = _latentJobs.begin(); it != _latentJobs.end();) {
	//	if (it->get()->Run(g_deltaTime)) {
	//		it = _latentJobs.erase(it);
	//	} else {
	//		++it;
	//	}
	//}

	//for (auto it = _weakLatentJobs.begin(); it != _weakLatentJobs.end();) {
	//	auto p = it->lock();
	//	if (p) {
	//		if (p->Run(g_deltaTime)) {
	//			it = _weakLatentJobs.erase(it);
	//		} else {
	//			++it;
	//		}
	//	} else {
	//		// remove if weak pointer is invalid
	//		it = _weakLatentJobs.erase(it);
	//	}
	//}
}

void OpenAnimationReplacer::RegisterStateData(IStateDataContainerHolder* a_obj)
{
	WriteLocker locker(_stateDataLock);

	_registeredStateDatas.emplace(a_obj);
}

void OpenAnimationReplacer::UnregisterStateData(IStateDataContainerHolder* a_obj)
{
	WriteLocker locker(_stateDataLock);

	_registeredStateDatas.erase(a_obj);
}

void OpenAnimationReplacer::RunStateDataUpdates()
{
	WriteLocker locker(_stateDataLock);

	for (auto it = _registeredStateDatas.begin(); it != _registeredStateDatas.end();) {
		const auto registeredStateDataContainer = *it;
		if (!registeredStateDataContainer->StateDataUpdate(g_deltaTime)) {
			it = _registeredStateDatas.erase(it);
		} else {
			++it;
		}
	}
}

void OpenAnimationReplacer::ForEachRegisteredStateData(std::function<void(IStateDataContainerHolder*)> a_func) const
{
	ReadLocker locker(_stateDataLock);

	for (const auto& registeredStateDataContainer : _registeredStateDatas) {
		a_func(registeredStateDataContainer);
	}
}

void OpenAnimationReplacer::InitDefaultProjects() const
{
	// create a dummy male and female character to force the behaviors to load
	if (const auto npcFactory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESNPC>()) {
		if (auto newNPC = npcFactory->Create()) {
			if (const auto playerBase = RE::TESForm::LookupByID<RE::TESNPC>(0x7)) {
				newNPC->race = playerBase->race;
				TESForm_MakeTemporary(newNPC);

				if (const auto dummyMaleCharacter = CreateDummyCharacter(newNPC)) {
					dummyMaleCharacter->Load3D(false);
					//dummyMaleCharacter->Disable();
					//dummyMaleCharacter->SetDelete(true);
				}

				newNPC->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kFemale);
				if (const auto dummyFemaleCharacter = CreateDummyCharacter(newNPC)) {
					dummyFemaleCharacter->Load3D(false);
					//dummyFemaleCharacter->Disable();
					//dummyFemaleCharacter->SetDelete(true);
				}

				//newNPC->SetDelete(true);
			}
		}
	}
}

RE::Character* OpenAnimationReplacer::CreateDummyCharacter(RE::TESNPC* a_baseForm) const
{
	const size_t size = REL::Module::IsAE() ? 0x2B8 : 0x2B0;
	if (auto dummyCharacter = RE::malloc<RE::Character>(size)) {
		Character_ctor(dummyCharacter);
		TESForm_MakeTemporary(dummyCharacter);
		dummyCharacter->SetObjectReference(a_baseForm);

		return dummyCharacter;
	}

	return nullptr;
}

void OpenAnimationReplacer::AddModParseResult(Parsing::ModParseResult& a_parseResult)
{
	if (!a_parseResult.bSuccess) {
		return;
	}

	// Get replacer mod or create it if it doesn't exist
	auto replacerMod = GetReplacerMod(a_parseResult.path);
	if (!replacerMod) {
		auto newReplacerMod = std::make_unique<ReplacerMod>(false);
		newReplacerMod->LoadParseResult(a_parseResult);
		replacerMod = newReplacerMod.get();
		AddReplacerMod(a_parseResult.path, newReplacerMod);
	}

	for (auto& subModParseResult : a_parseResult.subModParseResults) {
		// Get submod or create it if it doesn't exist
		AddSubModParseResult(replacerMod, subModParseResult);
	}
}

void OpenAnimationReplacer::AddSubModParseResult(ReplacerMod* a_replacerMod, Parsing::SubModParseResult& a_parseResult)
{
	if (!a_replacerMod->HasSubMod(a_parseResult.path)) {
		auto newSubMod = std::make_unique<SubMod>(a_replacerMod);
		newSubMod->SetAnimationFiles(a_parseResult.animationFiles);
		newSubMod->LoadParseResult(a_parseResult);
		a_replacerMod->AddSubMod(newSubMod);
	}
}
