# Examples — organised into four buckets (see README.md):
#   example-models/  FSS-independent models + harnesses (run on their own)
#   fss-artefacts/   FSS-wrapped, dlopen-loadable artefacts (one per model)
#   federations/     wire >= 2 components together over a transport
#   tools/           drive or measure a single artefact (host probe, benchmark)
#
# Order matters: models provide sources/targets that artefacts consume, and
# artefacts provide targets that federations + tools consume.  Each bucket's
# CMakeLists gates its own children on the toolchains/targets they need.

add_subdirectory(example-models)
add_subdirectory(fss-artefacts)
add_subdirectory(federations)
add_subdirectory(tools)
