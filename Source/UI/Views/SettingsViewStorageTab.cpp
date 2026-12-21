#include "SettingsView.h"
#include "../../Common/AppTheme.h"
#include "../../Services/AudioAttachmentService.h"
#include "../../Services/ChordProService.h"
#include "../../Services/LibraryBackupService.h"

namespace tracks {

void SettingsView::initStorageAndBackupTab() {
    // Audio Storage & Lossless FLAC section
    styleSectionLabel(storageSectionLabel_);
    storagePathLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    storagePathLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    storagePathLabel_.setJustificationType(juce::Justification::centredLeft);
    storagePathLabel_.setMinimumHorizontalScale(0.75f);
    addAndMakeVisible(storagePathLabel_);

    storageStatsLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    storageStatsLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(storageStatsLabel_);

    chooseStorageButton_.setWantsKeyboardFocus(false);
    chooseStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    chooseStorageButton_.setTooltip("Select a local or external drive folder for song audio stems (e.g. an external SSD)");
    chooseStorageButton_.onClick = [this]() { handleChooseStorageFolder(); };
    addAndMakeVisible(chooseStorageButton_);

    resetStorageButton_.setWantsKeyboardFocus(false);
    resetStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    resetStorageButton_.setTooltip("Return audio storage to the default app folder");
    resetStorageButton_.onClick = [this]() { handleResetStorageFolder(); };
    addAndMakeVisible(resetStorageButton_);

    compressWavsButton_.setWantsKeyboardFocus(false);
    compressWavsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
    compressWavsButton_.setTooltip("Losslessly convert existing WAV stems in your library to FLAC (typically 60-75% smaller with zero quality loss)");
    compressWavsButton_.onClick = [this]() { handleCompressWavsToFlac(); };
    addAndMakeVisible(compressWavsButton_);

    storageStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    storageStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(storageStatusLabel_);

    // Chord Sheets Storage section
    styleSectionLabel(chordStorageSectionLabel_);
    chordStoragePathLabel_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    chordStoragePathLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    chordStoragePathLabel_.setJustificationType(juce::Justification::centredLeft);
    chordStoragePathLabel_.setMinimumHorizontalScale(0.75f);
    addAndMakeVisible(chordStoragePathLabel_);

    chordStorageStatsLabel_.setFont(juce::FontOptions(11.0f));
    chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    chordStorageStatsLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(chordStorageStatsLabel_);

    chooseChordStorageButton_.setWantsKeyboardFocus(false);
    chooseChordStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    chooseChordStorageButton_.setTooltip("Select a separate local, cloud-synced, or external folder for ChordPro chord sheets");
    chooseChordStorageButton_.onClick = [this]() { handleChooseChordStorageFolder(); };
    addAndMakeVisible(chooseChordStorageButton_);

    resetChordStorageButton_.setWantsKeyboardFocus(false);
    resetChordStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    resetChordStorageButton_.setTooltip("Return chord sheets storage to the default chord_sheets folder");
    resetChordStorageButton_.onClick = [this]() { handleResetChordStorageFolder(); };
    addAndMakeVisible(resetChordStorageButton_);

    chordStorageStatusLabel_.setFont(juce::FontOptions(11.0f));
    chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    chordStorageStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(chordStorageStatusLabel_);

    // Library Backup & Restore section
    styleSectionLabel(backupSectionLabel_);
    backupInfoLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    backupInfoLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    backupInfoLabel_.setJustificationType(juce::Justification::topLeft);
    backupInfoLabel_.setText("Create a compressed .zip backup of your library, songs, arrangements, audio tracks, chord sheets, and setlists, or restore from an existing backup file.",
                             juce::dontSendNotification);
    addAndMakeVisible(backupInfoLabel_);

    backupLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    backupLibraryButton_.onClick = [this]() { handleBackupLibrary(); };
    addAndMakeVisible(backupLibraryButton_);

    importBackupButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    importBackupButton_.onClick = [this]() { handleImportBackup(); };
    addAndMakeVisible(importBackupButton_);

    backupStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    backupStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(backupStatusLabel_);

}

void SettingsView::refreshStorageInfo() {
    const auto root = AudioAttachmentService::getAudioStorageRoot();
    const bool isCustom = AudioAttachmentService::isUsingCustomAudioStorageRoot();
    const auto stats = AudioAttachmentService::computeStorageStats(db_);
    const bool busy = backupBusy_.load() || storageBusy_.load();

    std::string displayPath = root.string();
    storagePathLabel_.setTooltip(displayPath);
    if (displayPath.size() > 54) {
        displayPath = "..." + displayPath.substr(displayPath.size() - 51);
    }
    storagePathLabel_.setText((isCustom ? "External/Custom: " : "Default: ") + displayPath,
                              juce::dontSendNotification);
    storagePathLabel_.setColour(juce::Label::textColourId,
                                stats.available ? AppTheme::textLight : AppTheme::warningAmber);

    if (!stats.available) {
        storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        storageStatsLabel_.setText("Drive not connected - click-only mode remains available",
                                   juce::dontSendNotification);
    } else if (stats.totalFiles == 0) {
        storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        storageStatsLabel_.setText("No audio stems stored yet (new WAVs auto-save as lossless FLAC)",
                                   juce::dontSendNotification);
    } else {
        std::string summary = std::to_string(stats.totalFiles) +
                              (stats.totalFiles == 1 ? " stem (" : " stems (") +
                              AudioAttachmentService::formatByteSize(stats.totalBytes) + ")";
        if (stats.wavFiles > 0) {
            summary += " - " + std::to_string(stats.wavFiles) +
                       (stats.wavFiles == 1 ? " WAV (" : " WAVs (") +
                       AudioAttachmentService::formatByteSize(stats.wavBytes) + ") can compress";
            storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        } else {
            summary += " - Lossless FLAC ready";
            storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        }
        storageStatsLabel_.setText(summary, juce::dontSendNotification);
    }

    chooseStorageButton_.setEnabled(!busy);
    resetStorageButton_.setEnabled(!busy && isCustom);
    compressWavsButton_.setEnabled(!busy && stats.available && stats.wavFiles > 0);
    compressWavsButton_.setButtonText(stats.wavFiles > 0
                                          ? ("Compress " + juce::String(stats.wavFiles) +
                                             (stats.wavFiles == 1 ? " WAV to FLAC" : " WAVs to FLAC"))
                                          : "All Tracks Compressed (FLAC)");

    refreshChordStorageInfo();
}

void SettingsView::refreshChordStorageInfo() {
    const auto root = ChordProService::getChordSheetsRoot();
    const bool isCustom = ChordProService::isUsingCustomChordSheetsRoot();
    const auto stats = ChordProService::computeStorageStats();
    const bool busy = backupBusy_.load() || storageBusy_.load();

    std::string displayPath = root.string();
    chordStoragePathLabel_.setTooltip(displayPath);
    if (displayPath.size() > 54) {
        displayPath = "..." + displayPath.substr(displayPath.size() - 51);
    }
    chordStoragePathLabel_.setText((isCustom ? "External/Custom: " : "Default: ") + displayPath,
                                   juce::dontSendNotification);
    chordStoragePathLabel_.setColour(juce::Label::textColourId,
                                     stats.available ? AppTheme::textLight : AppTheme::warningAmber);

    if (!stats.available) {
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        chordStorageStatsLabel_.setText("Folder not connected - check drive or path",
                                        juce::dontSendNotification);
    } else if (stats.totalFiles == 0) {
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        chordStorageStatsLabel_.setText("No chord sheets stored in this folder yet",
                                        juce::dontSendNotification);
    } else {
        std::string summary = std::to_string(stats.totalFiles) +
                              (stats.totalFiles == 1 ? " chord sheet (" : " chord sheets (") +
                              AudioAttachmentService::formatByteSize(stats.totalBytes) + ")";
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        chordStorageStatsLabel_.setText(summary, juce::dontSendNotification);
    }

    chooseChordStorageButton_.setEnabled(!busy);
    resetChordStorageButton_.setEnabled(!busy && isCustom);
}

void SettingsView::setFileOperationsBusy(bool busy) {
    backupLibraryButton_.setEnabled(!busy);
    importBackupButton_.setEnabled(!busy);
    chooseStorageButton_.setEnabled(!busy);
    resetStorageButton_.setEnabled(!busy && AudioAttachmentService::isUsingCustomAudioStorageRoot());
    chooseChordStorageButton_.setEnabled(!busy);
    resetChordStorageButton_.setEnabled(!busy && ChordProService::isUsingCustomChordSheetsRoot());
    if (busy) {
        compressWavsButton_.setEnabled(false);
    }
}

void SettingsView::handleChooseStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto currentRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::File initialDir(currentRoot.string());
    if (!initialDir.exists()) {
        initialDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    }

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Audio Storage Folder (Local or External Drive)",
        initialDir);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.isDirectory()) return;
            safeThis->confirmAndRunStorageMigration(std::filesystem::path(chosen.getFullPathName().toStdString()), false);
        });
}

void SettingsView::handleResetStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;
    if (!AudioAttachmentService::isUsingCustomAudioStorageRoot()) return;
    confirmAndRunStorageMigration(AudioAttachmentService::getDefaultAudioStorageRoot(), true);
}

void SettingsView::confirmAndRunStorageMigration(const std::filesystem::path& targetRoot, bool isReset) {
    const auto stats = AudioAttachmentService::computeStorageStats();
    const auto currentRoot = AudioAttachmentService::getAudioStorageRoot();
    if (currentRoot.lexically_normal() == targetRoot.lexically_normal()) {
        storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        storageStatusLabel_.setText("Audio storage is already using that folder.", juce::dontSendNotification);
        return;
    }

    if (!stats.available || stats.totalFiles == 0) {
        runStorageMigration(targetRoot, StorageMigrationMode::PointOnly);
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::String title = isReset ? "Reset Audio Storage to Default" : "Change Audio Storage Folder";
    juce::String body = "You currently have " + juce::String(stats.totalFiles) +
                        (stats.totalFiles == 1 ? " audio file (" : " audio files (") +
                        juce::String(AudioAttachmentService::formatByteSize(stats.totalBytes)) +
                        ") stored in the current folder.\n\nNew location:\n" +
                        juce::String(targetRoot.string()) +
                        "\n\nMove existing audio files to the new folder, or just switch the folder pointer?";

    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        title,
        body,
        "Move Audio",
        "Switch Only",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, targetRoot](int result) {
            if (safeThis == nullptr || result == 0) return;
            const auto mode = (result == 1) ? StorageMigrationMode::MoveFiles : StorageMigrationMode::PointOnly;
            safeThis->runStorageMigration(targetRoot, mode);
        }));
}

void SettingsView::runStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode) {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    storageStatusLabel_.setText("Updating audio storage folder...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis, targetRoot, mode]() {
        audioEngine_.clearAllCachedAudio();

        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->storageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = AudioAttachmentService::migrateAudioStorage(db_, targetRoot, mode, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->storageStatusLabel_.setColour(juce::Label::textColourId,
                                                    res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->storageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleChooseChordStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto currentRoot = ChordProService::getChordSheetsRoot();
    juce::File initialDir(currentRoot.string());
    if (!initialDir.exists()) {
        initialDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    }

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Chord Sheets Storage Folder (Local, Cloud, or External Drive)",
        initialDir);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.isDirectory()) return;
            safeThis->confirmAndRunChordStorageMigration(
                std::filesystem::path(chosen.getFullPathName().toStdString()), false);
        });
}

void SettingsView::handleResetChordStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;
    if (!ChordProService::isUsingCustomChordSheetsRoot()) return;
    confirmAndRunChordStorageMigration(ChordProService::getDefaultChordSheetsRoot(), true);
}

void SettingsView::confirmAndRunChordStorageMigration(const std::filesystem::path& targetRoot, bool isReset) {
    const auto stats = ChordProService::computeStorageStats();
    const auto currentRoot = ChordProService::getChordSheetsRoot();
    if (currentRoot.lexically_normal() == targetRoot.lexically_normal()) {
        chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        chordStorageStatusLabel_.setText("Chord sheets storage is already using that folder.", juce::dontSendNotification);
        return;
    }

    if (!stats.available || stats.totalFiles == 0) {
        runChordStorageMigration(targetRoot, StorageMigrationMode::PointOnly);
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::String title = isReset ? "Reset Chord Sheets Folder to Default" : "Change Chord Sheets Folder";
    juce::String body = "You currently have " + juce::String(stats.totalFiles) +
                        (stats.totalFiles == 1 ? " chord sheet (" : " chord sheets (") +
                        juce::String(AudioAttachmentService::formatByteSize(stats.totalBytes)) +
                        ") stored in the current folder.\n\nNew location:\n" +
                        juce::String(targetRoot.string()) +
                        "\n\nMove existing chord sheets to the new folder, or just switch the folder pointer?";

    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        title,
        body,
        "Move Charts",
        "Switch Only",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, targetRoot](int result) {
            if (safeThis == nullptr || result == 0) return;
            const auto mode = (result == 1) ? StorageMigrationMode::MoveFiles : StorageMigrationMode::PointOnly;
            safeThis->runChordStorageMigration(targetRoot, mode);
        }));
}

void SettingsView::runChordStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode) {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    chordStorageStatusLabel_.setText("Updating chord sheets folder...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis, targetRoot, mode]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->chordStorageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = ChordProService::migrateChordSheetsStorage(db_, targetRoot, mode, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->chordStorageStatusLabel_.setColour(juce::Label::textColourId,
                                                         res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->chordStorageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleCompressWavsToFlac() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    const auto stats = AudioAttachmentService::computeStorageStats(db_);
    if (!stats.available || stats.wavFiles <= 0) {
        refreshStorageInfo();
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        "Compress WAVs to Lossless FLAC",
        "Convert " + juce::String(stats.wavFiles) +
            (stats.wavFiles == 1 ? " WAV file (" : " WAV files (") +
            juce::String(AudioAttachmentService::formatByteSize(stats.wavBytes)) +
            ") to lossless FLAC?\n\nAudio quality and sample-exact Beat Grid timing remain 100% identical, while typically saving 60-75% disk space. Original WAV files are removed only after each FLAC is verified.",
        "Compress",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis](int result) {
            if (safeThis == nullptr || result == 0) return;
            safeThis->runCompressWavsToFlac();
        }));
}

void SettingsView::runCompressWavsToFlac() {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    storageStatusLabel_.setText("Compressing WAV tracks to lossless FLAC...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis]() {
        audioEngine_.clearAllCachedAudio();

        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->storageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = AudioAttachmentService::compressLibraryWavsToFlac(db_, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->storageStatusLabel_.setColour(juce::Label::textColourId,
                                                    res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->storageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && res.convertedFiles > 0 && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleBackupLibrary() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto now = juce::Time::getCurrentTime();
    juce::String defaultName = "MDinabox_Backup_" + now.formatted("%Y-%m-%d") + ".zip";
    auto defaultDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    auto initialFile = defaultDir.getChildFile(defaultName);

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Save Library Backup",
        initialFile,
        "*.zip");

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (chosen == juce::File()) return;

            if (!chosen.hasFileExtension(".zip")) {
                chosen = chosen.withFileExtension(".zip");
            }
            safeThis->runExportBackup(chosen.getFullPathName().toStdString());
        });
}

void SettingsView::handleImportBackup() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto defaultDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Library Backup",
        defaultDir,
        "*.zip");

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.existsAsFile()) return;

            juce::String zipPath = chosen.getFullPathName();
            juce::String fileName = chosen.getFileName();

            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                "Import Library Backup",
                "Importing \"" + fileName + "\" will replace your current library, songs, tracks, and sets.\n\nDo you want to continue?",
                "Import",
                "Cancel",
                safeThis.getComponent(),
                juce::ModalCallbackFunction::create([safeThis, zipPath](int result) {
                    if (safeThis == nullptr || result == 0) return;
                    safeThis->runImportBackup(zipPath.toStdString());
                }));
        });
}

void SettingsView::runExportBackup(const std::string& destZipPath) {
    if (backupWorker_.joinable()) {
        backupWorker_.join();
    }
    backupBusy_.store(true);
    setFileOperationsBusy(true);
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    backupStatusLabel_.setText("Starting library backup...", juce::dontSendNotification);

    const auto tracksRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::Component::SafePointer<SettingsView> safeThis(this);

    backupWorker_ = std::thread([this, safeThis, destZipPath, tracksRoot]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->backupStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = LibraryBackupService::exportBackup(db_, destZipPath, tracksRoot, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->backupBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->storageBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->backupStatusLabel_.setColour(juce::Label::textColourId,
                                                   res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->backupStatusLabel_.setText(res.message, juce::dontSendNotification);
        });
    });
}

void SettingsView::runImportBackup(const std::string& srcZipPath) {
    if (backupWorker_.joinable()) {
        backupWorker_.join();
    }
    backupBusy_.store(true);
    setFileOperationsBusy(true);
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    backupStatusLabel_.setText("Starting backup import...", juce::dontSendNotification);

    const auto tracksRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::Component::SafePointer<SettingsView> safeThis(this);

    backupWorker_ = std::thread([this, safeThis, srcZipPath, tracksRoot]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->backupStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto beforeReplaceCb = [this]() {
            audioEngine_.clearAllCachedAudio();
        };

        auto res = LibraryBackupService::importBackup(db_, srcZipPath, tracksRoot, beforeReplaceCb, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->backupBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->storageBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->backupStatusLabel_.setColour(juce::Label::textColourId,
                                                   res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->backupStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onLibraryImported) {
                safeThis->onLibraryImported();
            }
        });
    });
}

void SettingsView::layoutStorageAndBackupTab(juce::Rectangle<int> fullArea) {
    auto layoutAudioCard = [&](juce::Rectangle<int> bounds) {
        if (bounds.getHeight() < 110) return;
        auto card = bounds.reduced(16, 12);
        storageSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(6);
        storagePathLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(4);
        storageStatsLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(10);

        auto folderRow = card.removeFromTop(28);
        const int chooseW = std::min(156, std::max(110, (folderRow.getWidth() - 10) / 2));
        const int resetW = std::min(126, std::max(96, folderRow.getWidth() - chooseW - 10));
        chooseStorageButton_.setBounds(folderRow.removeFromLeft(chooseW));
        folderRow.removeFromLeft(10);
        resetStorageButton_.setBounds(folderRow.removeFromLeft(resetW));

        card.removeFromTop(8);
        auto flacRow = card.removeFromTop(28);
        compressWavsButton_.setBounds(flacRow.removeFromLeft(std::min(250, flacRow.getWidth())));

        card.removeFromTop(8);
        storageStatusLabel_.setBounds(card);
    };

    auto layoutChordCard = [&](juce::Rectangle<int> bounds) {
        if (bounds.getHeight() < 110) return;
        auto card = bounds.reduced(16, 12);
        chordStorageSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(6);
        chordStoragePathLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(4);
        chordStorageStatsLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(10);

        auto folderRow = card.removeFromTop(28);
        const int chooseW = std::min(156, std::max(110, (folderRow.getWidth() - 10) / 2));
        const int resetW = std::min(126, std::max(96, folderRow.getWidth() - chooseW - 10));
        chooseChordStorageButton_.setBounds(folderRow.removeFromLeft(chooseW));
        folderRow.removeFromLeft(10);
        resetChordStorageButton_.setBounds(folderRow.removeFromLeft(resetW));

        card.removeFromTop(10);
        chordStorageStatusLabel_.setBounds(card);
    };

    if (fullArea.getWidth() >= 760) {
        auto col = fullArea.withWidth(std::min(960, fullArea.getWidth()));

        // Top row: Audio Storage (left) & Chord Sheets Storage (right) side-by-side
        auto topRow = col.removeFromTop(std::min(214, col.getHeight()));
        const int leftW = (topRow.getWidth() - 16) / 2;
        storageCardBounds_ = topRow.removeFromLeft(leftW);
        topRow.removeFromLeft(16);
        chordStorageCardBounds_ = topRow;
        layoutAudioCard(storageCardBounds_);
        layoutChordCard(chordStorageCardBounds_);

        col.removeFromTop(16);

        // Bottom row: Library Backup & Restore full-width
        backupCardBounds_ = col.removeFromTop(std::min(168, col.getHeight()));
    } else {
        auto col = fullArea.withWidth(std::min(760, fullArea.getWidth()));
        storageCardBounds_ = col.removeFromTop(std::min(210, col.getHeight()));
        layoutAudioCard(storageCardBounds_);
        col.removeFromTop(12);
        chordStorageCardBounds_ = col.removeFromTop(std::min(166, col.getHeight()));
        layoutChordCard(chordStorageCardBounds_);
        col.removeFromTop(12);
        backupCardBounds_ = col.removeFromTop(std::min(164, col.getHeight()));
    }

    if (backupCardBounds_.getHeight() >= 100) {
        auto card = backupCardBounds_.reduced(16, 12);
        backupSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(6);
        backupInfoLabel_.setBounds(card.removeFromTop(34));
        card.removeFromTop(10);

        auto btnRow = card.removeFromTop(30);
        backupLibraryButton_.setBounds(btnRow.removeFromLeft(168));
        btnRow.removeFromLeft(10);
        importBackupButton_.setBounds(btnRow.removeFromLeft(168));

        card.removeFromTop(8);
        backupStatusLabel_.setBounds(card);
    }
}

} // namespace tracks
