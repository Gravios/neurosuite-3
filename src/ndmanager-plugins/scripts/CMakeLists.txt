set(_ndm_scripts
    # ndm: one front end for the steps (ndm detectspikes, ndm configure,
    # ndm list probes|spikegroups|programs|steps, ndm help); lists via ndm_list.py.
    ndm
    cnt duration
    ndm_clean ndm_concatenate ndm_extractchannels ndm_extractemg ndm_extractleds
    ndm_detectspikes ndm_extractspikes ndm_extractspikes_sdiff
    ndm_extractspikes_stderiv ndm_functions ndm_custody ndm_bandpass ndm_hipass ndm_lfp ndm_mergedat
    ndm_aom2dat ndm_plx2dat ndm_edf2lfp ndm_ncs2dat ndm_nev2evt ndm_nvt2spots ndm_pca ndm_pca_stderiv ndm_pca_multichannel ndm_refeaturize ndm_recolorchannels
    ndm_reorderchannels ndm_resample ndm_smi2sts ndm_smr2dat ndm_smr2evt
    ndm_denoiseuniform ndm_klustakwik ndm_spikegrouper
    ndm_slicebinary
    ndm_spikecleaner
    ndm_start ndm_transcodevideo ndm_tsp2sts
    ndm_estimatedrift
    # Site layout of a wire bundle (tetrode/octrode) with no probe geometry,
    # from channel coherence (.dat/.fil) and spike amplitude profiles; groups
    # with a known geometry calibrate it.  Backed by process_estimategeometry.py.
    ndm_estimategeometry
    ndm_applydrift
    ndm_driftcorrect
    ndm_decomposecollisions
    # Automatic cluster curation.  Learns KEEP/DISCARD/MERGE decisions from
    # (raw KlustaKwik, manually curated) .clu pairs using scale-invariant
    # cluster-geometry features (covariance eigenvalue spectrum, Mahalanobis
    # NN gap, split-axis alignment, shank-whitened separation), so one model
    # transfers across shanks/probes.  mode=train accumulates across sessions
    # into a persistent model; mode=apply replays it on fresh output.  Backed
    # by process_autoklusta.py (installed in the Python-helpers block below).
    ndm_autoklusta
    ndm_localise
    ndm_setupgroups
    ndm_stripdat
    ndm_redetectspikes
    # The cleaning history of a recording: signal bases <session>-<lineage>
    # (e, s<round>), the <session>.lineage record, replay of a retired one.
    ndm_lineage
    # A pipeline stop point: the run pauses until curation is done (ndm_start
    # resumes after it).
    ndm_gate
    # Realign spike snippets to their true energy peak before PCA.  The
    # extracted snippet is centred at the threshold-crossing sample T, but
    # the true waveform peak may sit at T±δ — when δ varies across spikes
    # of the same neuron, PCA sees multiple shifted copies and KlustaKwik
    # over-splits.  Re-extracts each snippet from the raw .fil at the true
    # peak, updates .res / .spk in place, archives the original .res to
    # .res.<g>.prealign, and clears stale .fet / .pca so the caller must
    # re-run ndm_pca / ndm_pca_stderiv.  Backed by process_alignspikes
    # (already installed via src/process_alignspikes/CMakeLists.txt).
    ndm_alignspikes
    # Second-pass spike re-extraction + shadow clustering.  The _stderiv
    # variant re-uses the spatial-derivative detection pipeline's
    # extensions (.spkD / .fetD / .pcaD); the plain variant works on raw
    # .spk / .fet / .pca.  Both commit atomically via a sandbox --out
    # stem and preserve .bak backups of the pre-merge files.
    ndm_reextractspikes
    # Re-cluster the unmatched residual bin left by process_shadowcluster.
    # Runs KlustaKwik on just the .fet rows whose .clu == unmatched_id,
    # then merges sub-cluster IDs back into the live .clu with an offset
    # so they don't collide with existing shadow/parent IDs.
    ndm_subcluster_unmatched
    # Drift-aware template matching per cluster group.  Sibling of
    # KiloKlustaKwik's Phase 6b (mean-subtraction merge) that tracks
    # cluster mean waveforms through sliding time windows and merges
    # pairs whose smoothed trajectories converge.  Backed by
    # process_drifttracker (installed via its own subdirectory).
    ndm_drifttracker
    ndm_xml2yaml
    # Show a session's databank layout, or move its files to another (formats/databank.md).
    ndm_databank
    pad process_renameevents_SPWR process_renameevents_TMaze
    process_reorderclusters rn
    # Spike subtraction pipeline (Python executables without .py extension)
    process_subtractspikes
    process_mergespikes
)

if(WIN32)
    # Windows: the scripts run under Git Bash; see NdmWindowsLaunchers.cmake.
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/NdmWindowsLaunchers.cmake")
    ndm_windows_launchers(${_ndm_scripts})
else()
    install(PROGRAMS ${_ndm_scripts}
        DESTINATION "${CMAKE_INSTALL_BINDIR}")
    # Tab completion for ndm (bash-completion loads it on demand by name).
    install(FILES ndm.bash-completion
        DESTINATION "${CMAKE_INSTALL_DATADIR}/bash-completion/completions"
        RENAME ndm)
endif()

# What `ndm version` and `ndm doctor` read in an install: neurosuite-3's version, the contract with
# fiber-kit and the command-line lexicon kept (cli-lexicon.toml).  A source tree reads the top-level files.
if(DEFINED neurosuite-3_VERSION AND NOT "${neurosuite-3_VERSION}" STREQUAL "")
    set(_ndm_version "${neurosuite-3_VERSION}")
else()
    set(_ndm_version "${PROJECT_VERSION}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version.txt" "${_ndm_version}\n")
set(_ndm_share "${CMAKE_CURRENT_BINARY_DIR}/version.txt")
foreach(_f contract.yaml cli-lexicon.toml)
    if(EXISTS "${CMAKE_SOURCE_DIR}/${_f}")
        list(APPEND _ndm_share "${CMAKE_SOURCE_DIR}/${_f}")
    endif()
endforeach()
install(FILES ${_ndm_share} DESTINATION "${CMAKE_INSTALL_DATADIR}/neurosuite-3")

# The project template `ndm init` copies.  ndmanager installs the same file
# for File > New from Project Template; installed here as well so that a build
# without ndmanager has it.
set(_session_template "${CMAKE_CURRENT_SOURCE_DIR}/../../../templates/template.yaml")
if(EXISTS "${_session_template}")
    install(FILES "${_session_template}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/ndmanager/templates"
        RENAME session-template.yaml)
endif()

# Python helpers installed alongside their bash drivers so each script can
# find its helper via its own directory; also land on PATH for direct use.
install(PROGRAMS
    process_estimatedrift.py
    process_applydrift.py
    process_driftcorrect.py
    process_autoklusta.py
    process_localise.py
    process_estimategeometry.py
    ndm_list.py
    process_setupgroups.py
    process_sourceyaml.py
    process_edfconvert.py
    kk_build_prior.py
    kk_resolve_prior.py
    adaptmodel.py
    adapt_format.py
    ndm_resolve_io.py
    ndm_pipeline.py
    ndm_subrecord.py
    probe_geometry.py
    ndm_sdiffpattern.py
    process_spikefilter.py
    process_fet_phase.py
    DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Man pages.  The helpers with a .docbook page:
foreach(_page IN ITEMS cnt duration pad process_reorderclusters rn)
    add_manpage(${_page})
endforeach()
# Every ndm command: its .docbook page when it has one, else the page generated
# from its entry in the command reference (doc/ndmanager-plugins/commands), so
# `man ndm_<step>` works for every step.
set(_ndm_docdir "${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/ndmanager-plugins/commands")
foreach(_page IN LISTS _ndm_scripts)
    if(NOT _page MATCHES "^ndm(_|$)")
        continue()
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_page}.docbook")
        add_manpage(${_page})
    else()
        add_md_manpage(${_page} "${_ndm_docdir}")
    endif()
endforeach()
