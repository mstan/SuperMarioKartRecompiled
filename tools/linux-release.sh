# Title metadata and payload requirements for the engine release driver.
APP_NAME="SuperMarioKart"
RELEASE_SLUG="SuperMarioKartSNESRecomp"        # matches the windows zip prefix
CMAKE_TARGET="SuperMarioKartSNESRecomp"
ROM_EXTS="sfc smc"
EXTRA_ARGS=""
REGEN_CMD="bash tools/regen.sh --no-tests"
PREBUILD_CMD=""
POSTBUILD_CMD=""
BOXART=""                                    # AppImage icon source (optional; SMK ships none)
EXTRA_PAYLOAD=()                             # repo-relative files -> usr/bin/
# Release-owned mod catalog: packaging fails if the built tree is missing one
# of these rather than shipping an AppImage with an empty Mods page.
REQUIRED_MOD_MANIFESTS=(
  "packages/super-mario-kart.enhancement.viewports/1.3.0/manifest.toml"
)
PROD_CMAKE_FLAGS=( -DSNESRECOMP_ENABLE_TRACE=OFF )
DEBUG_CMAKE_FLAGS=( -DSNESRECOMP_ENABLE_TRACE=ON )

MOD_CATALOG_DIRS=(.)
