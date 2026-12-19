---
title: Packager Command Line
document_id: generated-package-cli
locale: en
generated: true
---

# Packager Command Line

> Generated reference. Do not edit this page directly. Update `BuildTools/PackageInterface.json` or `BuildTools/package.py`, then run `python BuildTools/docs_package.py --write`.

[Index](index.md) | [Declaration](declaration.md) | [Matrix](matrix.md) | [Payloads](payloads.md) | [CLI](cli.md) | [Canonical JSON](../../../generated/package.json)

CMake normally invokes this internal CLI once for each `BINARY` clause. Direct callers must provide the same build hash, config, input, and output context.

```text
usage: package.py [-h] -maincfg MAINCFG -buildhash BUILDHASH -devname DEVNAME -nicename NICENAME -target {Server,Client,Mapper,Baker,AnimationViewer,ParticleViewer,GeometryViewer} -platform {Windows,Linux,Android,macOS,iOS,Web} -arch ARCH
                  [-expect-client-runtime EXPECT_CLIENT_RUNTIME] -pack PACK -config CONFIG -input INPUT [-binary-output-postfix BINARY_OUTPUT_POSTFIX] -output OUTPUT [-resource-pack-compress-level {0,1,2,3,4,5,6,7,8,9}]
                  [-resource-pack-jobs RESOURCE_PACK_JOBS] [-resource-pack-hash-library RESOURCE_PACK_HASH_LIBRARY] [-bundle-compress-level {0,1,2,3,4,5,6,7,8,9}] [-linux-portable-tools LINUX_PORTABLE_TOOLS]
                  [-linux-extra-library LINUX_EXTRA_LIBRARY] [-linux-ca-setting LINUX_CA_SETTING] [-linux-ca-bundle LINUX_CA_BUNDLE]

FOnline packager

options:
  -h, --help            show this help message and exit
  -maincfg MAINCFG      Main config path
  -buildhash BUILDHASH  build hash
  -devname DEVNAME      Dev game name
  -nicename NICENAME    Representable game name
  -target {Server,Client,Mapper,Baker,AnimationViewer,ParticleViewer,GeometryViewer}
                        package target type
  -platform {Windows,Linux,Android,macOS,iOS,Web}
                        platform type
  -arch ARCH            architectures to include (divided by +)
  -expect-client-runtime EXPECT_CLIENT_RUNTIME
                        Client variant whose runtime payload this server package must distribute, as Platform:arch[:postfix]. Repeatable
  -pack PACK            package type
  -config CONFIG        config name
  -input INPUT          input dir (from FO_OUTPUT_PATH)
  -binary-output-postfix BINARY_OUTPUT_POSTFIX
                        suffix appended to binary output dir names
  -output OUTPUT        output dir
  -resource-pack-compress-level {0,1,2,3,4,5,6,7,8,9}
                        override the resource pack compression level (zlib scale: 0 stores, 9 is the strongest)
  -resource-pack-jobs RESOURCE_PACK_JOBS
                        maximum concurrent resource archives (default: FO_RESOURCE_PACK_JOBS or 1)
  -resource-pack-hash-library RESOURCE_PACK_HASH_LIBRARY
                        explicit host FNV-1a library; otherwise discover it under input Binaries/BuildTools-*
  -bundle-compress-level {0,1,2,3,4,5,6,7,8,9}
                        override the bundle compression level (zlib scale: 0 stores, 9 is the strongest)
  -linux-portable-tools LINUX_PORTABLE_TOOLS
                        SHA256-verified Portable/AppImage tool cache (default: user cache directory)
  -linux-extra-library LINUX_EXTRA_LIBRARY
                        Explicit Linux dlopen library path or SONAME to bundle; repeatable
  -linux-ca-setting LINUX_CA_SETTING
                        Optional application setting that receives the bundled CA path, for native TLS consumers
  -linux-ca-bundle LINUX_CA_BUNDLE
                        CA certificate bundle to include (default: packaging environment system trust bundle)
```

| Stable ID | Argument | Required | Action | Choices | Default | Description |
| --- | --- | --- | --- | --- | --- | --- |
| <a id="entry-package-cli-argument-maincfg-f67b1f55d3"></a><code>package.cli.argument.maincfg</code> | <code>-maincfg</code> | yes | <code>store</code> | - | - | Main config path |
| <a id="entry-package-cli-argument-buildhash-0f1d295e2a"></a><code>package.cli.argument.buildhash</code> | <code>-buildhash</code> | yes | <code>store</code> | - | - | build hash |
| <a id="entry-package-cli-argument-devname-3db5dd1123"></a><code>package.cli.argument.devname</code> | <code>-devname</code> | yes | <code>store</code> | - | - | Dev game name |
| <a id="entry-package-cli-argument-nicename-7324a6526f"></a><code>package.cli.argument.nicename</code> | <code>-nicename</code> | yes | <code>store</code> | - | - | Representable game name |
| <a id="entry-package-cli-argument-target-3abbb688eb"></a><code>package.cli.argument.target</code> | <code>-target</code> | yes | <code>store</code> | <code>Server</code>, <code>Client</code>, <code>Mapper</code>, <code>Baker</code>, <code>AnimationViewer</code>, <code>ParticleViewer</code>, <code>GeometryViewer</code> | - | package target type |
| <a id="entry-package-cli-argument-platform-24b87674f7"></a><code>package.cli.argument.platform</code> | <code>-platform</code> | yes | <code>store</code> | <code>Windows</code>, <code>Linux</code>, <code>Android</code>, <code>macOS</code>, <code>iOS</code>, <code>Web</code> | - | platform type |
| <a id="entry-package-cli-argument-arch-77a6c93f85"></a><code>package.cli.argument.arch</code> | <code>-arch</code> | yes | <code>store</code> | - | - | architectures to include (divided by +) |
| <a id="entry-package-cli-argument-expect-client-runtime-98533a6d8d"></a><code>package.cli.argument.expect_client_runtime</code> | <code>-expect-client-runtime</code> | no | <code>append</code> | - | - | Client variant whose runtime payload this server package must distribute, as Platform:arch[:postfix]. Repeatable |
| <a id="entry-package-cli-argument-pack-97cdb74296"></a><code>package.cli.argument.pack</code> | <code>-pack</code> | yes | <code>store</code> | - | - | package type |
| <a id="entry-package-cli-argument-config-6b9914184e"></a><code>package.cli.argument.config</code> | <code>-config</code> | yes | <code>store</code> | - | - | config name |
| <a id="entry-package-cli-argument-input-e00f0e4f00"></a><code>package.cli.argument.input</code> | <code>-input</code> | yes | <code>append</code> | - | - | input dir (from FO_OUTPUT_PATH) |
| <a id="entry-package-cli-argument-binary-output-postfix-9e412853dd"></a><code>package.cli.argument.binary_output_postfix</code> | <code>-binary-output-postfix</code> | no | <code>store</code> | - | <code>-</code> | suffix appended to binary output dir names |
| <a id="entry-package-cli-argument-output-2ae5ff278c"></a><code>package.cli.argument.output</code> | <code>-output</code> | yes | <code>store</code> | - | - | output dir |
| <a id="entry-package-cli-argument-resource-pack-compress-level-1a964b7b3f"></a><code>package.cli.argument.resource_pack_compress_level</code> | <code>-resource-pack-compress-level</code> | no | <code>store</code> | <code>0</code>, <code>1</code>, <code>2</code>, <code>3</code>, <code>4</code>, <code>5</code>, <code>6</code>, <code>7</code>, <code>8</code>, <code>9</code> | - | override the resource pack compression level (zlib scale: 0 stores, 9 is the strongest) |
| <a id="entry-package-cli-argument-resource-pack-jobs-82d960426c"></a><code>package.cli.argument.resource_pack_jobs</code> | <code>-resource-pack-jobs</code> | no | <code>store</code> | - | <code>1</code> | maximum concurrent resource archives (default: FO_RESOURCE_PACK_JOBS or 1) |
| <a id="entry-package-cli-argument-resource-pack-hash-library-adae8db29e"></a><code>package.cli.argument.resource_pack_hash_library</code> | <code>-resource-pack-hash-library</code> | no | <code>store</code> | - | - | explicit host FNV-1a library; otherwise discover it under input Binaries/BuildTools-* |
| <a id="entry-package-cli-argument-bundle-compress-level-b8ad3a9fba"></a><code>package.cli.argument.bundle_compress_level</code> | <code>-bundle-compress-level</code> | no | <code>store</code> | <code>0</code>, <code>1</code>, <code>2</code>, <code>3</code>, <code>4</code>, <code>5</code>, <code>6</code>, <code>7</code>, <code>8</code>, <code>9</code> | - | override the bundle compression level (zlib scale: 0 stores, 9 is the strongest) |
| <a id="entry-package-cli-argument-linux-portable-tools-61b2554952"></a><code>package.cli.argument.linux_portable_tools</code> | <code>-linux-portable-tools</code> | no | <code>store</code> | - | <code>-</code> | SHA256-verified Portable/AppImage tool cache (default: user cache directory) |
| <a id="entry-package-cli-argument-linux-extra-library-8a0a663645"></a><code>package.cli.argument.linux_extra_library</code> | <code>-linux-extra-library</code> | no | <code>append</code> | - | - | Explicit Linux dlopen library path or SONAME to bundle; repeatable |
| <a id="entry-package-cli-argument-linux-ca-setting-85ea0758c0"></a><code>package.cli.argument.linux_ca_setting</code> | <code>-linux-ca-setting</code> | no | <code>store</code> | - | <code>-</code> | Optional application setting that receives the bundled CA path, for native TLS consumers |
| <a id="entry-package-cli-argument-linux-ca-bundle-d84d566344"></a><code>package.cli.argument.linux_ca_bundle</code> | <code>-linux-ca-bundle</code> | no | <code>store</code> | - | - | CA certificate bundle to include (default: packaging environment system trust bundle) |
