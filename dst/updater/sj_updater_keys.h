/*
** StarveJIT Auto-Updater Public Keys & Static Endpoints
**
** Public keys correspond to tools/release/updater_{primary,spare}.pub.
** Secret keys NEVER reside in the repository (~/.config/starvejit/keys/).
** Once any valid manifest signed by SJ_UPDATER_SPARE_PUBKEY_B64 is observed,
** the updater permanently records primary_revoked=1 and rejects all future
** manifests signed by SJ_UPDATER_PRIMARY_PUBKEY_B64.
*/
#ifndef SJ_UPDATER_KEYS_H
#define SJ_UPDATER_KEYS_H

#define SJ_UPDATER_PRIMARY_PUBKEY_B64 \
  "RWRxS9gQfssPuIgg1Ay+Q/MjBrjRZaBVVQalwju7mXuO0A8p27cV4r+o"

#define SJ_UPDATER_SPARE_PUBKEY_B64 \
  "RWTIIzHDkc1/PNsCW9ttFP5l83xXEJxvz1pouEzmpnX9DnoC9bS9GSUk"

#define SJ_UPDATER_DEFAULT_MANIFEST_URL \
  "https://github.com/f1sherb0y/StarveJIT/releases/latest/download/manifest.json"

#define SJ_UPDATER_DEFAULT_MINSIG_URL \
  "https://github.com/f1sherb0y/StarveJIT/releases/latest/download/manifest.json.minisig"

#define SJ_UPDATER_DEFAULT_RELEASE_BASE_URL \
  "https://github.com/f1sherb0y/StarveJIT/releases/download"

#define SJ_UPDATER_STEAM_APP_ID      "322330"
#define SJ_UPDATER_WORKSHOP_ITEM_ID  "3853257361"

#endif /* SJ_UPDATER_KEYS_H */
