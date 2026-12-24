#ifndef VERSION_H
#define VERSION_H

// Local builds use the default version below.
// The GitHub Actions workflow replaces this with the actual tag version.
#define FIRMWARE_VERSION "dev"
#define DEV_BUILD

// GitHub repository for OTA update checks ("owner/repo").
// The release workflow replaces this with the repository it runs in, so forks
// automatically serve OTA updates from their own releases.
#define OTA_GITHUB_REPO "joojoooo/OpenChess"
#define OTA_GITHUB_API_URL "https://api.github.com/repos/" OTA_GITHUB_REPO "/releases/latest"

#endif // VERSION_H
