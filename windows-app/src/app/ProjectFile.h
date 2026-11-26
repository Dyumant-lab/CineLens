#pragma once

#include "engine/Model.h"

#include <QString>
#include <QStringList>

#include <functional>

// CineLens project files (.cinelens): readable JSON holding the media list, the timeline with
// every clip setting, and the playhead.
namespace projectfile {

inline constexpr const char* kExtension = "cinelens";
inline constexpr int kFormatVersion = 1;

// Writes atomically (a temporary file renamed into place), so a crash while saving never
// damages the previous version. `originalPath` is stored for autosaves.
bool save(const QString& path, const cl::Project& project, int64_t playhead, QString& error,
          const QString& originalPath = {});

struct Loaded {
    cl::Project project;
    int64_t playhead = 0;
    QStringList offline;  // media that could not be found (kept as offline clips)
    QString originalPath; // set in autosave files
};

// Media that moved is looked for next to the project file; if still missing, `locate` is asked
// for its new path (return empty to leave it offline).
using LocateFn = std::function<QString(const QString& missingPath)>;
bool load(const QString& path, Loaded& out, QString& error, const LocateFn& locate);

} // namespace projectfile
