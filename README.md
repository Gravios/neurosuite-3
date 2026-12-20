<h1><picture>
  <source media="(max-width: 600px)" srcset="doc/images/banner-narrow.png">
  <img src="doc/images/banner.png" width="100%" alt="neurosuite-3">
</picture></h1>


From a raw recording to sorted single units: convert and filter the signal, detect and sort spikes automatically, curate by hand, and check everything against the LFP, events and the animal's position. GPU acceleration is optional; a CPU build is always produced.


Spike sorting and electrophysiology visualization: a **Qt 6 / C++20** revival of [Neurosuite](https://buzsakilab.com/wp/resources/neurosuite/), the toolchain for extracellular recordings that **Lynn Hazan** wrote in **György Buzsáki**'s lab with **Michaël Zugaro** (Hazan, Zugaro & Buzsáki, *J. Neurosci. Methods* 155:207–216, 2006; on [SourceForge](https://sourceforge.net/projects/neurosuite/) and [GitHub](https://github.com/neurosuite)). KiloKlustaKwik builds on **Kenneth D. Harris**'s KlustaKwik.


## Start here

| To… | Read |
|---|---|
| Sort your first recording | [First-time spike sort](doc/workflows/first-time-sort.md) |
| Install or build | [INSTALL.md](doc/INSTALL.md) (Linux, Windows, macOS) · [BUILD.md](doc/BUILD.md) (options) |
| Learn the programs | [User and pipeline docs](doc/README.md) · [NeuroScope handbook](doc/site/docs/handbook/01-introduction.md) · in every app: **Help ▸ Handbook** (F1) |
| Look up a term | [Glossary](doc/GLOSSARY.md) |
| Work on the code | [Developer guide](doc/dev/DEVELOPER_GUIDE.md) · [Contributing](.github/CONTRIBUTING.md) |

All documentation online: **https://gravios.github.io/neurosuite-3/** [![docs](https://img.shields.io/github/actions/workflow/status/Gravios/neurosuite-3/docs.yml?branch=main&label=docs&labelColor=0E2236&logo=github&logoColor=white)](https://github.com/Gravios/neurosuite-3/actions/workflows/docs.yml)

## Quick start

**Linux and macOS**

```bash
sudo apt install cmake ninja-build        # macOS: brew install cmake ninja
git clone --recurse-submodules https://github.com/Gravios/neurosuite-3.git
cd neurosuite-3
cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DNS_INSTALL_DEPS=ON
cmake --build build
cmake --install build
```

**Windows**

```bat
scripts\install-deps-windows.bat
cmake --preset windows
cmake --build --preset windows
cmake --install build
```

- With Ninja (`-G Ninja`) the build runs only as many jobs at once as the memory holds. With the default Makefile generator, give a job count (`cmake --build build -j 4`): a bare `--parallel` there starts every job at once and can make the machine stop responding.
- Build with no conda environment (also not `base`) and no other virtual environment active (`conda deactivate`): CMake otherwise picks up the environment's libraries and the programs may not start. Details: [INSTALL.md](doc/INSTALL.md#before-you-build-leave-conda-and-other-environments).
- `-DNS_INSTALL_DEPS=ON` installs the required packages (apt, Homebrew, vcpkg); leave it out to manage them yourself. On Windows, `install-deps-windows.bat` installs the compiler, the libraries (vcpkg) and Qt, and the install puts the programs on your `PATH`.
- `--recurse-submodules` also gets [cli-lexicon](https://github.com/Gravios/cli-lexicon), the command-line vocabulary `ndm` shares with fiber-kit (`external/cli-lexicon`; the tests check `ndm` against it). The build does not need it. Getting it later and updating it: [INSTALL.md](doc/INSTALL.md#cli-lexicon-a-submodule).
- Build types, GPU backends, skipping a component (`-DNS_SKIP_KILOKLUSTAKWIK=ON`), sanitizers and reproducing CI: [BUILD.md](doc/BUILD.md). Each platform step by step: [INSTALL.md](doc/INSTALL.md).

## Platforms

| Platform | CI | Notes |
|---|---|---|
| **Linux** | [![linux CI](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-linux.yml/badge.svg?branch=main)](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-linux.yml) | Ubuntu 24.04 and newer, Debian 12, WSL2. |
| **Windows** | [![windows CI](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-windows.yml/badge.svg?branch=main)](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-windows.yml) | Visual Studio 2022. The `ndm_*` steps run from cmd and PowerShell through Git Bash. |
| **macOS** | [![macos CI](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-macos.yml/badge.svg?branch=main)](https://github.com/Gravios/neurosuite-3/actions/workflows/ci-macos.yml) | Apple silicon, Homebrew. Metal (Apple GPU) and Accelerate paths. |

## The programs

<details>
<summary><img src="src/ndmanager/src/app-ndmanager.svg" width="28" align="center" alt=""> <b>NDManager</b>: set up a session and its pipeline</summary>

- Edits the session `.yaml`: acquisition, probes and channel groups, and every step's parameters with their help; an **Add** list shows the parameters a step reads.
- A Pipeline tab that builds and saves the processing pipeline as a graph, with the plugins grouped by purpose.
- Session templates to export and apply, and a probe library (43 NeuroNexus models) with a geometry editor.
- It edits the pipeline; the steps themselves run in a terminal.

Manual: [doc/ndmanager/README.md](doc/ndmanager/README.md)

</details>

<details>
<summary><img src="doc/images/ndmanager-plugins.svg" width="28" align="center" alt=""> <b>ndmanager-plugins</b>: the command-line pipeline</summary>

- `ndm_*` steps (bash, driving C++ `process_*` programs and Python modules) from a raw recording to sorted spikes.
- **Conversion:** Neuralynx, CED, AlphaOmega and Plexon (`.plx`, `.pl2`) to `.dat`; the AlphaOmega and Plexon converters also fill in the session file.
- **Detection and features:** a zero-phase Butterworth high-pass by default, spatial-derivative detection (`sdiff`, `stderiv`), extraction, PCA. Every per-group file is named for its method (`SESSION.<type>.<method>.N`), so methods coexist in one session.
- **After sorting:** re-extraction at a lower threshold, spike subtraction (`ndm_stripdat`) and re-detection, drift estimation and correction, collision decomposition, localization, learned curation (`ndm_autoklusta`), empirical priors from curation logs.
- External sorters plug in through the ndm plugin protocol, for example [fiber-kit](https://github.com/Gravios/fiber-kit) as `ndm_fiber-kit` ([details](doc/ndmanager-plugins/commands/ndm_klustakwik.md#external-sorter-ndm_fiber-kit)).

Manual: [doc/ndmanager-plugins/README.md](doc/ndmanager-plugins/README.md)

</details>

<details>
<summary><img src="doc/images/kiloklustakwik.svg" width="28" align="center" alt=""> <b>KiloKlustaKwik</b>: automatic spike sorting</summary>

- Classification EM on the features of each group (`.fet.<method>.N` to `.clu.<method>.N`), built on Kenneth D. Harris's KlustaKwik.
- Chunked for multi-hour recordings with electrode drift; `-ChunkMinutes 0` gives the original two-phase CEM.
- Three-tier parameters (group, session, defaults), waveform realignment built in, and GPU E-steps (CUDA, HIP, SYCL, Metal).

Manual: [doc/kiloklustakwik/README.md](doc/kiloklustakwik/README.md)

</details>

<details>
<summary><img src="src/klusters/src/app-klusters.svg" width="28" align="center" alt=""> <b>Klusters</b>: curate the clusters by hand</summary>

- One electrode group at a time in synchronized views: inspect, split, merge and reassign clusters, every edit undoable.
- [Hierarchical clustering](doc/klusters/hierarchical-clustering.md) into fibers and atoms, template curation, t-SNE and oblique views, multi-lasso, DipSplit and watershed splits, merge recommendations, drift / template / residual matrices, waveform realignment.
- Rebindable keys and mouse, and a right-click radial menu.
- Collisions: **Mark Collisions** finds the rows that also hold a second unit's spike (it must be there in every waveform space) and names that unit; the row is then shown with it subtracted, and **Add Residual Spikes as Clusters** makes rows of the partners' spikes that no row held, saved into the open stage.
- All-or-nothing saves that skip unchanged files, autosave for crash recovery, and a curation log (`.cur`) that the curation and prior-training tools learn from.

Manual: [doc/klusters/README.md](doc/klusters/README.md)

</details>

<details>
<summary><img src="src/neuroscope/src/app-neuroscope.svg" width="28" align="center" alt=""> <b>NeuroScope</b>: view signals, spikes, events and position</summary>

- Scrollable multi-channel traces of the wideband, LFP or filtered file, with spikes, waveforms, clusters, events and the animal's position overlaid.
- A multitaper spectral view, several display tabs, and a session file (`.nrs`) that remembers the display.
- The [NeuroScope handbook](doc/site/docs/handbook/01-introduction.md) is built in: **Help ▸ Handbook** (F1).

Manual: [doc/neuroscope/README.md](doc/neuroscope/README.md)

</details>

- **One session file.** Every tool reads the session `.yaml`; start from [`templates/template.yaml`](templates/template.yaml).
- **Shared libraries:** libklustersshared (Qt widgets, the key and mouse binding engine, YAML parameter I/O) and [libneurosuite-core](src/libneurosuite-core/docs/FILE_FORMATS.md)

## Workflows

Walkthroughs across the toolchain ([all of them](doc/workflows/README.md)). The standard path, in order:

1. [Processing the raw `.dat`](doc/workflows/raw-dat-processing.md): convert, describe the probe, remove the EMG, filter
2. [Spike ELT](doc/workflows/spike-elt.md): detect and extract the spikes, where the files are, features
3. [Multi-round curation with fiber-kit](doc/workflows/two-round-cleaning.md): sort, curate, subtract, detect lower, sort again, merge the rounds

Single tasks:

- [First-time spike sort](doc/workflows/first-time-sort.md): acquire, process, sort, curate
- [Cluster curation](doc/workflows/cluster-curation.md): split, merge, realign and nudge
- [Re-extract with a lower threshold](doc/workflows/re-extract-lower-threshold.md): recover weak units
- [Iterative refinement](doc/workflows/iterative-refinement.md): strip, re-detect, re-sort
- [Drift correction](doc/workflows/drift-correction.md) · [Collision decomposition](doc/workflows/collision-decomposition.md) · [Empirical priors](doc/workflows/empirical-priors.md)

## GPU acceleration

Optional and detected at build time; the CPU (OpenMP) path is always built.

| Component | CUDA | HIP | SYCL | Metal | Accelerates |
|---|:-:|:-:|:-:|:-:|---|
| kiloklustakwik | ✓ | ✓ | ✓ | ✓ | CEM E-step, waveform realignment |
| kiloklustakwik, fiber stage | ✓ | ✓² | | | Fiber clustering of a group |
| klusters | ✓ | ✓ | ✓ | ✓ | Grouping Assistant |
| klusters | ✓ | ✓² | ✓³ | | Core cut (Split Off Spurious Spikes), the realignment's PCA refine |
| neuroscope | ✓ | ✓² | | | Spectrogram FFT (cuFFT, hipFFT) |
| `ndm_hipass` | ✓ | ✓² | | ✓¹ | Butterworth and median high-pass filters |
| `ndm_detectspikes` | ✓ | ✓² | | ✓¹ | Noise thresholds |
| `ndm_spikegrouper` | ✓ | ✓² | | ✓¹ | Channel grouping |
| `ndm_extractemg` | ✓ | ✓ | ✓ | | EMG extraction |
| `ndm_decomposecollisions` | opt-in | | | | Collision decomposition fit |

¹ Metal results are still to be compared with the CPU on a Mac (`scripts/metal_validate.sh`).

² Built with ROCm (5.7) and compiled for gfx1030, gfx1100, gfx90a and gfx908, but not yet run on an AMD GPU. These kernels are the CUDA sources compiled as HIP, except Klusters' own `.hip` files.

³ Not yet compiled with oneAPI. The core cut needs double precision: on a GPU without it (the Arc integrated GPUs) it runs on the CPU.

On a machine with a GPU, `ctest -R klusters_test_gpu_parity --output-on-failure` compares Klusters' GPU kernels with their CPU loops on whichever backend the build picks.

Toolkit setup (CUDA including Blackwell / sm_120, ROCm, oneAPI): [BUILD.md §4](doc/BUILD.md) · [doc/gpu](doc/gpu/README.md).

## Across the suite

- **Qt 6 / C++20** in every program, one YAML parameter format, native Windows and macOS builds.
- **Optional GPU acceleration** with a CPU path always built (see [GPU acceleration](#gpu-acceleration)).
- **Current manuals** in every program (**F1**) and [online](https://gravios.github.io/neurosuite-3/).

Full history: [CHANGELOG.md](CHANGELOG.md).

## Contributing

Patch discipline, coding standards and the build-and-verify workflow: [CONTRIBUTING.md](.github/CONTRIBUTING.md). Architecture and internals: [DEVELOPER_GUIDE.md](doc/dev/DEVELOPER_GUIDE.md).

## License

neurosuite-3 is free software under the **GNU General Public License, version 3 or (at your option) any later version**, with no warranty; see [LICENSE](LICENSE).

Bundled third-party parts keep their own compatible licenses:

| Part | License |
|---|---|
| Vendored libsamplerate fallback | GPL-2.0-or-later |
| KDE-derived page-dialog classes (`libklustersshared/src/gui/page/`) | LGPL-2.0-or-later |
| Qt-derived helper in `ndmanager` | LGPL-2.1 / GPL-3.0 |
| Oxygen icons | LGPL-3.0-or-later |
