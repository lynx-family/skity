# Skity Xcframework

This directory contains the cmake script and other resources to build the skity xcframework.
Note:
1. The xcframework only contains static library. Since we do not provide code sign in this project.
2. The xcframework contains:
    - arm64 and x86_64 architecture for MacOS
    - arm64 architecture for iOS
    - x86_64 and arm64 architecture for iOS simulator
3. The xcframework does not provide module.modulemap, which means does not provide any API for swift project.

## Install with CocoaPods

Add [Lynx Specs](https://github.com/lynx-family/Specs) to the Podfile. Keep
the CocoaPods CDN for dependencies and older versions published to Trunk.
Replace `<version>` with a version listed under `skity/` in Lynx Specs,
without the leading `v`.

```ruby
source 'https://github.com/lynx-family/Specs.git'
source 'https://cdn.cocoapods.org/'

target 'MyApp' do
  pod 'skity', '<version>'
end
```

Run `pod install --repo-update`. For a release that has not been indexed yet,
use its podspec URL in place of the version declaration.

```ruby
pod 'skity', :podspec => 'https://github.com/lynx-family/skity/releases/download/v1.1.0-alpha.8/skity.podspec'
```

## Publish a release

The [publish release workflow](../../.github/workflows/publis_release.yml)
uses the Lynx Specs GitHub App. Make the Actions variable `SPECS_REPO_APP_ID`
and secret `SPECS_REPO_APP_PRIVATE_KEY` available to `lynx-family/skity`.
The app needs Contents read and write access to `lynx-family/Specs` and
permission to push to its `master` branch.

Publishing a GitHub release or pre-release uploads `skity.framework-<tag>.zip`
and `skity.podspec` to that release. The workflow validates the published
assets with CocoaPods, adds `skity/<version>/skity.podspec.json` to Lynx Specs
and checks the file on the remote branch. The binary stays on GitHub Releases.

To index an existing release, run **publish release** from `main` in GitHub
Actions with its full tag (for example, `v1.1.0-alpha.8`). This checks the
published podspec against the template on the selected branch and only updates
Lynx Specs. It skips Android publishing and leaves release assets unchanged.
An identical entry succeeds without a new commit. A conflicting entry fails
without overwriting the published version.

## Build Xcframework

We provide a python script to build the xcframework [pack_skity_framework.py](../../tools/pack_skity_framework.py)
Just run this script in project root directory.

```bash

python3 tools/pack_skity_framework.py

```

If everything goes well, you will get a xcframework file in `out` directory.
The xcframework file name is `skity.xcframework`.

