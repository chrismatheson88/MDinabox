#include "TransportSubWidgets.h"

namespace tracks {

void TransportComponent::setMasterVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    masterSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setClickVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    clickSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setGuideVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    guideSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setTrackVolumeNormalized(int trackIndex, float norm01) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size())) return;
    trackStrips_[static_cast<size_t>(trackIndex)]->setVolumeNormalized(norm01);
}

float TransportComponent::getMasterVolumeNormalized() const {
    return static_cast<float>(std::clamp((masterSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}

float TransportComponent::getClickVolumeNormalized() const {
    return static_cast<float>(std::clamp((clickSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}

float TransportComponent::getGuideVolumeNormalized() const {
    return static_cast<float>(std::clamp((guideSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}


void TransportComponent::refreshAvailableChannels(int numChannels) {
    int count = std::max(1, numChannels);
    const bool countChanged = (count != lastDeviceChannelCount_);
    lastDeviceChannelCount_ = count;

    populateChannelCombo(clickChannelBox_, count);
    clickChannelBox_.setSelectedId(std::clamp(audioEngine_.getClickChannel() + 1, 1, count), juce::dontSendNotification);

    populateChannelCombo(guideChannelBox_, count);
    guideChannelBox_.setSelectedId(std::clamp(audioEngine_.getGuideChannel() + 1, 1, count), juce::dontSendNotification);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        trackStrips_[i]->updateChannelOptions(count,
                                              currentTracks_[i].outputChannel,
                                              currentTracks_[i].stereoOutput);
    }
    ambientPadPanel_.updateAvailableChannels(count);
    if (countChanged && layoutMode_ == LayoutMode::ExpandedPanel && activeRightDrawer_ == RightDrawerTab::Meters) {
        resized();
    }
}

void TransportComponent::syncClickSubdivisions(std::optional<int64_t> songId,
                                               bool enableEighths,
                                               bool enableSixteenths,
                                               float eighthsGain,
                                               float sixteenthsGain,
                                               bool enableAccent) {
    lastSongId_ = songId;
    accentToggle_.setToggleState(enableAccent, juce::dontSendNotification);
    baseEighthsEnabled_ = enableEighths;
    baseSixteenthsEnabled_ = enableSixteenths;
    eighthsToggle_.setToggleState(enableEighths, juce::dontSendNotification);
    sixteenthsToggle_.setToggleState(enableSixteenths, juce::dontSendNotification);
    eighthClickSlider_.setValue(linearToSliderDb(eighthsGain), juce::dontSendNotification);
    sixteenthClickSlider_.setValue(linearToSliderDb(sixteenthsGain), juce::dontSendNotification);

    audioEngine_.setClickAccentEnabled(enableAccent);
    audioEngine_.setClickSubdivisions(enableEighths, enableSixteenths);
    audioEngine_.setEighthClickGain(eighthsGain);
    audioEngine_.setSixteenthClickGain(sixteenthsGain);

    updateSubdivisionFaderVisibility();
    resized();
    repaint();
}

void TransportComponent::notifyClickSubdivisionsChanged() {
    const bool accent = accentToggle_.getToggleState();
    const bool e8 = eighthsToggle_.getToggleState();
    const bool e16 = sixteenthsToggle_.getToggleState();
    const float g8 = sliderDbToLinear(static_cast<float>(eighthClickSlider_.getValue()));
    const float g16 = sliderDbToLinear(static_cast<float>(sixteenthClickSlider_.getValue()));

    std::optional<int64_t> targetArrId;
    if (activeArrangementId_.has_value()) {
        targetArrId = activeArrangementId_;
        for (auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *targetArrId) {
                arr.clickAccent = accent;
                arr.clickEighths = e8;
                arr.clickSixteenths = e16;
                arr.clickEighthsGain = g8;
                arr.clickSixteenthsGain = g16;
                break;
            }
        }
    } else {
        clickOnlyAccent_ = accent;
        clickOnlyEighths_ = e8;
        clickOnlySixteenths_ = e16;
        clickOnlyEighthsGain_ = g8;
        clickOnlySixteenthsGain_ = g16;
    }

    if (!lastSongId_.has_value() || !onSongClickSubdivisionsChanged) return;
    onSongClickSubdivisionsChanged(*lastSongId_, targetArrId, e8, e16, g8, g16, accent);
}

bool TransportComponent::anySectionUsesEighths() const {
    if (isEffectiveClickOnlyMode()) return false;
    for (const auto& sec : currentSections_) {
        if (sec.clickEighths == 1) return true;
    }
    return false;
}

bool TransportComponent::anySectionUsesSixteenths() const {
    if (isEffectiveClickOnlyMode()) return false;
    for (const auto& sec : currentSections_) {
        if (sec.clickSixteenths == 1) return true;
    }
    return false;
}

bool TransportComponent::shouldShowEighthsFader() const {
    return eighthsToggle_.getToggleState() || baseEighthsEnabled_ || anySectionUsesEighths();
}

bool TransportComponent::shouldShowSixteenthsFader() const {
    return sixteenthsToggle_.getToggleState() || baseSixteenthsEnabled_ || anySectionUsesSixteenths();
}

void TransportComponent::updateSubdivisionFaderVisibility() {
    const bool showEighths = shouldShowEighthsFader();
    const bool showSixteenths = shouldShowSixteenthsFader();
    quarterClickSubLabel_.setVisible(layoutMode_ == LayoutMode::ExpandedPanel);
    eighthClickSlider_.setVisible(showEighths);
    eighthClickLabel_.setVisible(showEighths);
    sixteenthClickSlider_.setVisible(showSixteenths);
    sixteenthClickLabel_.setVisible(showSixteenths);
}

void TransportComponent::syncClickAndGuideChannels(int clickChannel, int guideChannel) {
    int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    clickChannelBox_.setSelectedId(std::clamp(clickChannel + 1, 1, count), juce::dontSendNotification);
    guideChannelBox_.setSelectedId(std::clamp(guideChannel + 1, 1, count), juce::dontSendNotification);
}

void TransportComponent::applyResolvedChannelRoutings(int numChannels,
                                                      int clickChannel,
                                                      int guideChannel,
                                                      const std::vector<std::pair<int, bool>>& trackRoutings) {
    const int count = std::max(1, numChannels);
    const bool countChanged = (count != lastDeviceChannelCount_);
    lastDeviceChannelCount_ = count;

    populateChannelCombo(clickChannelBox_, count);
    clickChannelBox_.setSelectedId(std::clamp(clickChannel + 1, 1, count), juce::dontSendNotification);

    populateChannelCombo(guideChannelBox_, count);
    guideChannelBox_.setSelectedId(std::clamp(guideChannel + 1, 1, count), juce::dontSendNotification);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        if (i < trackRoutings.size()) {
            currentTracks_[i].outputChannel = trackRoutings[i].first;
            currentTracks_[i].stereoOutput = trackRoutings[i].second;
        }
        trackStrips_[i]->updateChannelOptions(count,
                                              currentTracks_[i].outputChannel,
                                              currentTracks_[i].stereoOutput,
                                              false);
    }
    ambientPadPanel_.updateAvailableChannels(count);
    if (countChanged && layoutMode_ == LayoutMode::ExpandedPanel && activeRightDrawer_ == RightDrawerTab::Meters) {
        resized();
    }
}

void TransportComponent::setClickChannelSelection(int channelZeroIdx, bool notify) {
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    const int safeCh = std::clamp(channelZeroIdx, 0, count - 1);
    clickChannelBox_.setSelectedId(safeCh + 1, notify ? juce::sendNotificationSync : juce::dontSendNotification);
    if (!notify) {
        audioEngine_.setClickChannel(safeCh);
    }
}

void TransportComponent::setGuideChannelSelection(int channelZeroIdx, bool notify) {
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    const int safeCh = std::clamp(channelZeroIdx, 0, count - 1);
    guideChannelBox_.setSelectedId(safeCh + 1, notify ? juce::sendNotificationSync : juce::dontSendNotification);
    if (!notify) {
        audioEngine_.setGuideChannel(safeCh);
    }
}

void TransportComponent::setTrackChannelSelection(int trackIndex, int channelZeroIdx, bool stereoOutput, bool notify) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size()) ||
        trackIndex >= static_cast<int>(currentTracks_.size())) {
        return;
    }
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    const bool isStereoTrack = (currentTracks_[static_cast<size_t>(trackIndex)].numChannels != 1);
    const bool safeStereo = isStereoTrack && stereoOutput && (count >= 2);
    const int safeCh = safeStereo ? std::clamp(channelZeroIdx, 0, count - 2)
                                  : std::clamp(channelZeroIdx, 0, count - 1);
    if (!notify) {
        currentTracks_[static_cast<size_t>(trackIndex)].outputChannel = safeCh;
        currentTracks_[static_cast<size_t>(trackIndex)].stereoOutput = safeStereo;
        audioEngine_.setTrackOutputChannel(trackIndex, safeCh, safeStereo);
    }
    trackStrips_[static_cast<size_t>(trackIndex)]->updateChannelOptions(count, safeCh, safeStereo, notify);
}

int TransportComponent::getSelectedClickChannel() const {
    return std::max(0, clickChannelBox_.getSelectedId() - 1);
}

int TransportComponent::getSelectedGuideChannel() const {
    return std::max(0, guideChannelBox_.getSelectedId() - 1);
}

std::pair<int, bool> TransportComponent::getSelectedTrackChannel(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size())) {
        return { -1, false };
    }
    return trackStrips_[static_cast<size_t>(trackIndex)]->getSelectedChannelRouting();
}

void TransportComponent::syncTracksAvailability(std::optional<int64_t> songId,
                                                const std::vector<SongTrack>& tracks,
                                                bool hasLoadedTracks,
                                                const std::vector<SongSection>& sections) {
    currentSections_ = sections;
    updateSubdivisionFaderVisibility();
    lastSectionLeadingCount_ = audioEngine_.hasLeadingCountSection();
    lastSectionClickLoopMode_ = audioEngine_.isClickLoopMode();
    currentSectionSpans_ = lastSectionClickLoopMode_
                               ? buildClickLoopSectionSpans(currentSections_)
                               : buildSectionSpans(currentSections_, lastSectionLeadingCount_);
    beatPlayhead_.setSections(sections);
    std::vector<std::string> newPaths;
    newPaths.reserve(tracks.size());
    for (const auto& t : tracks) {
        if (!t.filePath.empty()) newPaths.push_back(t.filePath);
    }

    const bool hasTracks = hasLoadedTracks || !newPaths.empty();
    const bool isNewSong = (!songId.has_value() || songId != lastSongId_);
    const bool trackListChanged = isNewSong || (newPaths != lastTrackPaths_);

    if (!hasTracks) {
        audioEngine_.setUseTracks(false);
    } else {
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks);
    }

    lastSongId_ = songId;
    lastHadTracks_ = hasTracks;

    if (trackListChanged) {
        tapTempoTracker_.reset();
        lastTrackPaths_ = std::move(newPaths);
        currentTracks_.clear();
        for (const auto& t : tracks) {
            if (!t.filePath.empty()) currentTracks_.push_back(t);
        }
        clickSoloed_ = false;
        guideSoloed_ = false;
        trackSoloed_.assign(currentTracks_.size(), false);
        rebuildTrackStrips();
    } else {
        std::vector<SongTrack> filteredTracks;
        filteredTracks.reserve(tracks.size());
        for (const auto& t : tracks) {
            if (!t.filePath.empty()) filteredTracks.push_back(t);
        }
        if (filteredTracks.size() == currentTracks_.size() && filteredTracks.size() == trackStrips_.size()) {
            const int numDeviceChannels = std::max(1, audioEngine_.getCurrentOutputChannels());
            lastDeviceChannelCount_ = numDeviceChannels;
            for (size_t i = 0; i < filteredTracks.size(); ++i) {
                currentTracks_[i].id = filteredTracks[i].id;
                currentTracks_[i].gain = filteredTracks[i].gain;
                currentTracks_[i].muted = filteredTracks[i].muted;
                currentTracks_[i].outputChannel = filteredTracks[i].outputChannel;
                currentTracks_[i].stereoOutput = filteredTracks[i].stereoOutput;
                trackStrips_[i]->setGainSliderValue(currentTracks_[i].gain);
                trackStrips_[i]->updateChannelOptions(numDeviceChannels,
                                                      currentTracks_[i].outputChannel,
                                                      currentTracks_[i].stereoOutput,
                                                      false);
            }
        }
        updateTrackStripsEnabled();
        applyMixerMuteAndSoloStates();
        resized();
        repaint();
    }

    lastWaveformVersion_ = audioEngine_.getWaveformVersion();
    beatPlayhead_.setWaveformData(audioEngine_.getWaveformPeaks());
    auto layout = audioEngine_.getTimelineLayout();
    beatPlayhead_.setTimelineLayout(std::move(layout.barPositions),
                                    layout.waveformDurationFraction,
                                    layout.waveformStartFraction,
                                    std::move(layout.meterChanges));
    updateLiveChordPanelSection();
}


void TransportComponent::rebuildTrackStrips() {
    trackStrips_.clear();
    trackStripsContainer_ = std::make_unique<juce::Component>();

    const int numDeviceChannels = std::max(1, audioEngine_.getCurrentOutputChannels());
    lastDeviceChannelCount_ = numDeviceChannels;

    auto shortLabels = computeShortTrackLabels(currentTracks_);
    for (size_t i = 0; i < currentTracks_.size(); ++i) {
        const auto& trk = currentTracks_[i];
        int trackIdx = static_cast<int>(i);
        bool isStereoTrack = (trk.numChannels != 1); // 2+ channels (or unknown legacy 0) can route as stereo pair
        auto strip = std::make_unique<TrackStripComponent>(
            shortLabels[i],
            juce::String(trk.name),
            trk.gain,
            trk.muted,
            trk.outputChannel,
            trk.stereoOutput,
            isStereoTrack,
            numDeviceChannels,
            [this, trackIdx](float linearGain) {
                audioEngine_.setTrackGain(trackIdx, linearGain);
                if (trackIdx >= 0 && trackIdx < static_cast<int>(currentTracks_.size())) {
                    auto& t = currentTracks_[static_cast<size_t>(trackIdx)];
                    t.gain = linearGain;
                    if (onTrackGainChanged) {
                        onTrackGainChanged(t.id.value_or(0), linearGain);
                    } else if (t.id.has_value() && onTrackMixChanged) {
                        onTrackMixChanged(*t.id, linearGain, t.outputChannel, t.stereoOutput);
                    }
                }
            },
            [this, trackIdx](int ch, bool stereoOut) {
                audioEngine_.setTrackOutputChannel(trackIdx, ch, stereoOut);
                if (trackIdx >= 0 && trackIdx < static_cast<int>(currentTracks_.size())) {
                    auto& t = currentTracks_[static_cast<size_t>(trackIdx)];
                    t.outputChannel = ch;
                    t.stereoOutput = stereoOut;
                    if (onTrackChannelChanged) {
                        onTrackChannelChanged(t.id.value_or(0), t, ch, stereoOut);
                    } else if (t.id.has_value() && onTrackMixChanged) {
                        onTrackMixChanged(*t.id, t.gain, ch, stereoOut);
                    }
                }
            },
            [this, trackIdx]() { toggleTrackMute(trackIdx); },
            [this, trackIdx]() { toggleTrackSolo(trackIdx); });
        trackStripsContainer_->addAndMakeVisible(strip.get());
        trackStrips_.push_back(std::move(strip));
    }

    if (trackSoloed_.size() != currentTracks_.size()) {
        trackSoloed_.assign(currentTracks_.size(), false);
    }

    trackStripsViewport_.setViewedComponent(trackStripsContainer_.get(), false);
    updateTrackStripsEnabled();
    applyMixerMuteAndSoloStates();
    resized();
    repaint();
}

void TransportComponent::toggleClickMute() {
    clickMuted_ = !clickMuted_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleClickSolo() {
    clickSoloed_ = !clickSoloed_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleGuideMute() {
    guideMuted_ = !guideMuted_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleGuideSolo() {
    guideSoloed_ = !guideSoloed_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleTrackMute(int trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return;
    auto& t = currentTracks_[static_cast<size_t>(trackIndex)];
    t.muted = !t.muted;
    applyMixerMuteAndSoloStates();
    if (t.id.has_value() && onTrackMutedChanged) {
        onTrackMutedChanged(*t.id, t.muted);
    }
}

void TransportComponent::toggleTrackSolo(int trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return;
    if (trackSoloed_.size() != currentTracks_.size()) {
        trackSoloed_.assign(currentTracks_.size(), false);
    }
    trackSoloed_[static_cast<size_t>(trackIndex)] = !trackSoloed_[static_cast<size_t>(trackIndex)];
    applyMixerMuteAndSoloStates();
}

void TransportComponent::clearAllSolos() {
    bool changed = clickSoloed_ || guideSoloed_;
    clickSoloed_ = false;
    guideSoloed_ = false;
    for (size_t i = 0; i < trackSoloed_.size(); ++i) {
        if (trackSoloed_[i]) {
            trackSoloed_[i] = false;
            changed = true;
        }
    }
    if (changed || anySoloActive_) {
        applyMixerMuteAndSoloStates();
    }
}

bool TransportComponent::isTrackMuted(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return false;
    return currentTracks_[static_cast<size_t>(trackIndex)].muted;
}

bool TransportComponent::isTrackSoloed(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackSoloed_.size())) return false;
    return trackSoloed_[static_cast<size_t>(trackIndex)];
}

void TransportComponent::applyMixerMuteAndSoloStates() {
    std::vector<std::string> soloNames;
    if (clickSoloed_) soloNames.push_back("Click");
    if (guideSoloed_) soloNames.push_back("Guide");
    if (isUsingTracks()) {
        for (size_t i = 0; i < trackSoloed_.size() && i < currentTracks_.size(); ++i) {
            if (trackSoloed_[i]) {
                soloNames.push_back(currentTracks_[i].name.empty()
                                        ? ("Track " + std::to_string(i + 1))
                                        : currentTracks_[i].name);
            }
        }
    }
    const bool anySolo = !soloNames.empty();
    const bool soloBannerChanged = (anySolo != anySoloActive_);
    anySoloActive_ = anySolo;

    if (anySolo) {
        std::string namesStr;
        for (size_t i = 0; i < soloNames.size(); ++i) {
            if (i > 0) namesStr += ", ";
            namesStr += soloNames[i];
        }
        clearSoloBannerButton_.setButtonText("SOLO ACTIVE (" + juce::String(namesStr) + ") - Click to Clear Solo");
    }

    const bool clickSilenced = clickMuted_ || (anySolo && !clickSoloed_);
    const float clickLinear = clickSilenced ? 0.0f : sliderDbToLinear(static_cast<float>(clickSlider_.getValue()));
    if (onClickGainChanged) onClickGainChanged(clickLinear);
    else audioEngine_.setClickGain(clickLinear);
    styleMuteSoloButtons(clickMuteButton_, clickSoloButton_, clickMuted_, clickSoloed_, anySolo);
    const float subAlpha = clickSilenced ? 0.45f : 1.0f;
    quarterClickSubLabel_.setAlpha(subAlpha);
    eighthClickSlider_.setAlpha(subAlpha);
    eighthClickLabel_.setAlpha(subAlpha);
    sixteenthClickSlider_.setAlpha(subAlpha);
    sixteenthClickLabel_.setAlpha(subAlpha);

    const bool guideSilenced = guideMuted_ || (anySolo && !guideSoloed_);
    const float guideLinear = guideSilenced ? 0.0f : sliderDbToLinear(static_cast<float>(guideSlider_.getValue()));
    if (onGuideGainChanged) onGuideGainChanged(guideLinear);
    else audioEngine_.setGuideGain(guideLinear);
    styleMuteSoloButtons(guideMuteButton_, guideSoloButton_, guideMuted_, guideSoloed_, anySolo);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        const bool muted = currentTracks_[i].muted;
        const bool soloed = (i < trackSoloed_.size()) ? trackSoloed_[i] : false;
        const bool effectivelyMuted = muted || (anySolo && !soloed);
        audioEngine_.setTrackMuted(static_cast<int>(i), effectivelyMuted);
        trackStrips_[i]->setMuteSoloVisualState(muted, soloed, anySolo);
    }

    if (soloBannerChanged) {
        resized();
        repaint();
    }
}


void TransportComponent::updateTrackStripsEnabled() {
    const bool enabled = isUsingTracks();
    for (auto& strip : trackStrips_) {
        strip->setEnabled(enabled);
        strip->repaint();
    }
}

void TransportComponent::layoutTrackStrips(int viewportWidth,
                                           int viewportHeight,
                                           int stripGap,
                                           int targetStripW,
                                           int extraPxCount) {
    if (!trackStripsContainer_ || trackStrips_.empty()) return;

    const int gap = std::max(2, stripGap);
    const int count = static_cast<int>(trackStrips_.size());
    const int minStripW = 48;
    const int baseStripW = std::max(minStripW, targetStripW);
    const int totalRequiredW = count * baseStripW + std::max(0, extraPxCount) + gap * (count - 1);
    const bool needsScroll = (totalRequiredW > viewportWidth + 1);
    const int contentW = needsScroll ? totalRequiredW : viewportWidth;
    const int stripH = needsScroll
                           ? std::max(40, viewportHeight - trackStripsViewport_.getScrollBarThickness() - 2)
                           : viewportHeight;

    trackStripsContainer_->setSize(contentW, stripH);

    int x = 0;
    for (int i = 0; i < count; ++i) {
        int w = baseStripW + (!needsScroll && i < extraPxCount ? 1 : 0);
        if (!needsScroll && i == count - 1) {
            w = std::max(minStripW, contentW - x);
        }
        trackStrips_[static_cast<size_t>(i)]->setBounds(x, 0, w, stripH);
        x += w + gap;
    }
}


} // namespace tracks
