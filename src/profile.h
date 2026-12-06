// Ranches (save profiles) and save backups (src/profile.c).
//
// The launcher gives the game one save folder (HMP_PROFILE, the ranch called "Main")
// and keeps its backups in HMP_HOME/backups. Other ranches live in
// HMP_HOME/profiles/NAME/save, with their backups in HMP_HOME/profiles/NAME/backups.
// HMP_HOME/profile.txt names the ranch to play; the game reads its save once, at the
// start, so a change is made there: the mod picks the folder before the game asks for
// it. A backup to go back to is noted in HMP_HOME/restore.txt and copied over the save
// at the next start too (the game would write over it before then), after a backup of
// the save it replaces. Nothing here touches the game's real save.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PROFILE_NAME 17 // 16 characters
#define PROFILE_MAX 12
#define BACKUPS_KEEP 5

// At the start, before the game asks for its folder: save_dir (HMP_PROFILE, Main's)
// becomes the folder of the ranch to play, and a waiting restore is done. Runs once;
// later calls give the same folder. report: what it did, for the log.
void profile_pick(char *save_dir, size_t n, char *report, size_t rn);
bool profile_ready(void); // there is a launcher's folder to work from

const char *profile_now(void);  // the ranch being played ("Main")
const char *profile_next(void); // the ranch the next start plays
bool profile_set_next(const char *name);
// The ranches: Main first, then the others by name. Returns how many.
int profile_list(char names[][PROFILE_NAME], int max);
// A name for a new ranch: 1..16 letters, digits, spaces, '-' or '_', not one in use.
bool profile_name_ok(const char *name, char *why, size_t n);
// A new ranch: a copy of this one's save as it was last written, or an empty one (the
// game starts a new ranch there). The game's settings come along either way.
bool profile_new(const char *name, bool copy_this, char *why, size_t n);

// The backups of the ranch being played, newest first: file names
// ("save1-20261206-093000.dat"). Returns how many.
int profile_backups(char files[][64], int max);
// "6 Dec 09:30" for a backup's file name.
void profile_backup_label(const char *file, char *out, size_t n);
// Go back to that backup at the next start ("" or NULL: not any more).
bool profile_restore_next(const char *file);
const char *profile_restore_waiting(void); // the backup the next start goes back to ("" none)
// Path to the current ranch's backups folder (creating it if needed).
bool profile_backups_dir(char *out, size_t n);
