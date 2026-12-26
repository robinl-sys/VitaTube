# Stored data, logs and troubleshooting

## Files on the memory card

| Path | Purpose |
|---|---|
| `ux0:data/vitatube/auth.json` | Google sign-in tokens. Keep this file private. |
| `ux0:data/VitaTube/config.ini` | Settings |
| `ux0:data/VitaTube/history.dat` | Local watch history |
| `ux0:data/VitaTube/positions.txt` | Where to resume the last 100 videos; cleared together with the history |
| `ux0:data/VitaTube/searches.txt` | Recent searches |
| `ux0:data/VitaTube/subscriptions.txt` | Channels subscribed to without an account, on this console only |
| `ux0:data/VitaTube/account_channels.txt` | Copy of the account's list of subscribed channels; removed when signing out |
| `ux0:data/VitaTube/account_profile.txt`, `account_picture.jpg` | Name and picture of the account; removed when signing out |
| `ux0:data/VitaTube/thumbs/` | Thumbnail cache; files are removed after 7 days, and it is safe to delete |
| `ux0:data/VitaTube/stream.mp4`, `audio.m4a` | Temporary download of the current video, for the few that YouTube does not send in segments |
| `ux0:data/VitaTube/vitatube.log` | Log of the current run |
| `ux0:data/VitaTube/vitatube.1.log`, `vitatube.2.log` | Logs of the two runs before |

Logs can contain your search terms and the videos you opened. Check them before sharing.

## Common problems

| Problem | What to do |
|---|---|
| The app says there is no connection | Check Wi-Fi, and that the console's date and time are correct (HTTPS needs them) |
| Signing in fails | Check the connection and request a new code from the account screen |
| A video stream cannot be loaded | YouTube may not offer a compatible H.264 stream for that video; see the log |
| Playback keeps buffering at 720p 60 fps | Choose 720p or 480p in the player's quality menu |

## Nothing loads

The app checks the certificates of Google's servers against the list Google publishes at <https://pki.goog/roots.pem>, stored in `assets/certs/google-roots.pem`. If `vitatube.log` contains `[TLS] certificate refused`, check that the console's date and time are right. If they are, the list may be out of date: update the app, or replace the file and rebuild.

## Videos that never play

Some videos, for example some made for children, are offered by YouTube only with separate picture and sound, and serve only the first part to this app. They cannot be played.
