# Notes for coding agents

VitaTube is a YouTube client for the PlayStation Vita. See [How it works](docs/architecture.md) and [Building from source](docs/building.md).

## Making a release

1. Set `VITA_VERSION` in `CMakeLists.txt` (`00.30` stands for 0.3.0).
2. Bring the front page (`README.md`) up to date: the feature lists and the installation steps have to match the new version.
3. Take new screenshots for the front page and replace `docs/screenshots/home.png` and `docs/screenshots/settings.png`:
   - from the version that is being released, at the console's 960 x 544
   - not personalized: signed out, with no account name, picture, subscriptions or watch history in view
   - of the US front page: region United States and display language English (`region=US` and `lang=en` in `ux0:data/VitaTube/config.ini`)
   - look at each picture before committing it
4. Update the pages in `docs/` that the changes affect.
5. Build the VPK from the committed state and publish it as `VitaTube.vpk` with the tag `v<version>`. The release notes list the changes since the last release and the known limitations.
