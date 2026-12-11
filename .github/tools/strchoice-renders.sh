#!/bin/bash
# The choice params that SupportExt defines with defineChoiceParamByID() as
# StrChoice params: render a few openfx-misc plug-ins whose shared params are
# such params, in hostDemo with --strchoice (openfx 5053a492 or later: the host
# restores Choice params as StrChoice params and animates them, as Natron
# does), with a non-default option set by its option ID, and check that
# - the param is a StrChoice param with that ID (hostDemo --report), and
#   neither hostDemo nor the plug-in logged that the ID is none of its options;
# - the output equals the one of the plain hostDemo (Choice params) with the
#   same option set by index, which itself differs from the default render
#   (so the option matters; except for By, which isn't implemented yet: its
#   value doesn't change the output).
#
# Usage: HOSTDEMO=<hostDemo> strchoice-renders.sh PREFIX
#   PREFIX: where openfx-misc is installed (its bundles in PREFIX/OFX/Plugins).
#   HOSTDEMO: a hostDemo that has --strchoice (an older one fails the renders
#   with "unknown argument").
set -eo pipefail

# The cases: "name|hostDemo args|param|index|option ID|how the option is set
# ({} is the index or the ID)[|same]" (same: the option doesn't change the
# output, so the renders are only compared with each other).
CASES=(
  # Filter (ofxsFilter.h, animates): a key, on a rotated image
  "transform|-p net.sf.openfx.TransformPlugin -c filter rotate=30|filter|0|impulse|-s filter@0={}"
  # Extent and Output Components (ofxsGenerator.cpp; Output Components is
  # secret in the generator context, and needs a host with RGB images)
  "constant-extent|-p net.sf.openfx.ConstantPlugin -c general size=100,50|extent|1|size|extent={}"
  "constant-components|-p net.sf.openfx.ConstantPlugin -c general --components rgba,rgb,alpha|outputComponents|1|RGB|outputComponents={}"
  # Ramp Type (ofxsRamp.cpp; the Ramp plug-in keeps its old name, "type")
  "ramp|-p net.sf.openfx.Ramp -c general|type|4|smooth|type={}"
  # By (ofxsMaskMix.h, secret: not implemented yet), with Unpremult
  "invert-by|-p net.sf.openfx.Invert -c filter premult=1|premultChannel|0|r|premultChannel={}|same"
)

# An option ID that is none of the param's: hostDemo's warning (it then uses
# the default), or the Support library's log message (a plug-in that reads it)
readonly enums='is not one of its enums\|is none of its enums'

err() {
  echo "$*" >&2
}

# render NAME ARGS...: one hostDemo render (frames 0 and 1) into $work/NAME
render() {
  local d="${work}/$1"
  shift
  mkdir "${d}"
  if ! (cd "${d}" && OFX_PLUGIN_PATH="${work}/path" "${HOSTDEMO}" \
          --no-std-paths --no-cache --quiet -d float --format pfm -o out \
          --report report.json "$@" > log 2>&1); then
    cat "${d}/log" >&2
    err "FAIL  hostDemo $*"
    return 1
  fi
}

# same A B: the two renders wrote the same files, with the same contents
same() {
  local f
  (cd "${work}/$1" && ls out.*) > "${work}/files" || return 1
  (cd "${work}/$2" && ls out.*) | cmp -s - "${work}/files" || return 1
  while read -r f; do
    cmp -s "${work}/$1/${f}" "${work}/$2/${f}" || return 1
  done < "${work}/files"
}

# check CASE: render one case; returns 1 if it fails
check() {
  local name args param index id set nodiff got
  local -a a byindex byid
  IFS="|" read -r name args param index id set nodiff <<< "$1"
  read -r -a a <<< "${args}"
  read -r -a byindex <<< "${set//\{\}/${index}}"
  read -r -a byid <<< "${set//\{\}/${id}}"
  render "${name}-default" "${a[@]}" || return 1
  render "${name}-index" "${a[@]}" "${byindex[@]}" || return 1
  render "${name}-id" --strchoice "${a[@]}" "${byid[@]}" || return 1
  # the param is a StrChoice param whose value is the option ID
  got=$(python3 -c 'import json, sys
p = json.load(open(sys.argv[1]))["params"][sys.argv[2]]
print(p["type"], p["value"])' "${work}/${name}-id/report.json" "${param}" 2>&1) \
    || got="missing from the report (${got##*$'\n'})"
  if [[ "${got}" != "OfxParamTypeStrChoice ${id}" ]]; then
    err "FAIL  ${name}: with --strchoice, ${param} is \"${got}\"," \
        "not \"OfxParamTypeStrChoice ${id}\""
  elif grep -q "${enums}" "${work}/${name}-id/log"; then
    err "FAIL  ${name}: with --strchoice, ${id} is none of the options" \
        "of ${param}: $(grep "${enums}" "${work}/${name}-id/log")"
  elif [[ "${nodiff}" != same ]] \
       && same "${name}-default" "${name}-index"; then
    err "FAIL  ${name}: ${param}=${index} renders as the default"
  elif ! same "${name}-index" "${name}-id"; then
    err "FAIL  ${name}: ${param}=${id} (StrChoice) and ${param}=${index}" \
        "(Choice) render differently"
  else
    echo "OK    ${name}: ${param}=${id} (StrChoice) renders as" \
         "${param}=${index} (Choice)"
    return 0
  fi
  return 1
}

main() {
  local failed=0 c
  if [[ $# -ne 1 || -z "${HOSTDEMO:-}" ]]; then
    sed -n '/^# Usage/,/^set /p' "$0" | sed '$d; s/^# \{0,1\}//' >&2
    exit 1
  fi
  work=$(mktemp -d "${TMPDIR:-/tmp}/strchoice.XXXXXX")
  trap 'rm -rf "${work}"' EXIT
  mkdir "${work}/path"
  ln -s "$(cd "$1" && pwd)/OFX/Plugins/Misc.ofx.bundle" "${work}/path/"
  for c in "${CASES[@]}"; do
    check "${c}" || failed=1
  done
  exit "${failed}"
}

main "$@"
