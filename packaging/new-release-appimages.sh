#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Prepare verified stable AppImages, optionally uploading them to GitHub.
##
## Run from the repository after the release tag and its continuous AppImage
## builds are available. All five variants must match the release tag's source tree.
## Stable images have their update information cleared and have no zsync files.
## Files are retained in a unique temporary directory for review.
## Without -r, nothing is uploaded. Renaming does not change the embedded version.
##
## -v &lt;version&gt; Release version, without v (defaults to the newest version tag).
## -r Upload prepared files to the existing GitHub release.
## -h Print help.

set -eu

fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

version=
upload=false
while getopts "v:rh" option
do
	case $option in
		v) version=$OPTARG ;;
		r) upload=true ;;
		h)
			printf '%s\n' 'Usage: packaging/new-release-appimages.sh [-v version] [-r]' \
				'Without -r, prepare locally; nothing is uploaded.'
			exit 0 ;;
		*) exit 1 ;;
	esac
done
shift "$((OPTIND - 1))"
[ "$#" -eq 0 ] || fail 'Unexpected positional arguments'

for tool in git readelf dd wget awk sha256sum mktemp chmod mv rm
do
	command -v "$tool" > /dev/null || fail "Required tool not found: $tool"
done
if [ "$upload" = true ]
then
	command -v gh > /dev/null || fail 'Required tool not found: gh'
fi
if [ -z "$version" ]
then
	latest_tag=$(git tag --list --sort=-version:refname | LC_ALL=C awk '/^v[0-9]+\.[0-9]+(\.[0-9]+)?$/ {print; exit}')
	version=${latest_tag#v}
fi
printf '%s\n' "$version" | LC_ALL=C awk '/^[0-9]+\.[0-9]+(\.[0-9]+)?$/ {valid=1} END {exit !valid}' || fail 'Specify a release version with -v, for example -v 3.5'
latest_tag=v$version
orig_dir=$PWD
release_commit=$(git rev-parse --verify "$latest_tag^{commit}") || fail "Release tag not found: $latest_tag"
release_tree=$(git rev-parse --verify "$release_commit^{tree}")

tmp_dir=$(mktemp -d "${TMPDIR:-/tmp}/geeqie-appimages.XXXXXXXXXX")
trap 'printf "AppImage work directory: %s\n" "$tmp_dir" >&2' EXIT
printf 'Preparing %s from commit %s\n' "$latest_tag" "$release_commit"

strip_appimage_update_information()
{
	appimage="$1"

	# AppImages append a filesystem after the ELF runtime. objcopy discards it.
	# Keep the section and its size, but clear its contents in place.
	sections=$(LC_ALL=C readelf --section-headers --wide "$appimage")
	update_section=$(printf '%s\n' "$sections" | awk '
		{
		for (i = 1; i <= NF; i++)
			if ($i == ".upd_info" && $(i + 1) == "PROGBITS")
				print $(i + 3), $(i + 4)
		}')
	if [ -z "$update_section" ]
	then
		printf 'No update information section found in %s\n' "$appimage" >&2
		exit 1
	fi
	update_offset=$((0x${update_section% *}))
	update_size=$((0x${update_section#* }))
	dd if=/dev/zero of="$appimage" bs=1 seek="$update_offset" count="$update_size" conv=notrunc status=none
}

cd "$tmp_dir"
# Download and verify everything before modifying files or attempting an upload.
for variant in x86_64 minimal-x86_64 aarch64 minimal-aarch64 x86_64-debug
do
	case $variant in
		minimal-*) source_name="Geeqie-minimal-latest-${variant#minimal-}.AppImage" ;;
		*) source_name="Geeqie-latest-$variant.AppImage" ;;
	esac
	wget --no-verbose -O "$source_name" "https://github.com/BestImageViewer/geeqie/releases/download/continuous/$source_name"
	wget --no-verbose -O "$source_name.build-info.txt" "https://github.com/BestImageViewer/geeqie/releases/download/continuous/$source_name.build-info.txt"
	commit=$(awk '/^Commit: / {print $2}' "$source_name.build-info.txt")
	printf '%s\n' "$commit" | LC_ALL=C awk '/^[0-9a-f]+$/ && length($0) == 40 {valid=1} END {exit !valid}' || fail "Invalid source commit for $source_name"
	# Release preparation creates separate stable and master commits with the
	# same files. Accept either, but reject any actual source difference.
	build_tree=$(git -C "$orig_dir" rev-parse --verify "$commit^{tree}") || fail "Build commit $commit is unavailable locally; fetch the build branch and retry"
	[ "$build_tree" = "$release_tree" ] || fail "Source commit mismatch for $source_name: $commit has different files from $latest_tag ($release_commit)"
	build_type=$(awk '/^Build type: / {print $3}' "$source_name.build-info.txt")
	case $variant in
		x86_64-debug) expected_type=debug ;;
		*) expected_type=debugoptimized ;;
	esac
	[ "$build_type" = "$expected_type" ] || fail "Unexpected build type for $source_name: $build_type"
	expected_hash=$(awk -v name="$source_name" '$2 == name {print $1}' "$source_name.build-info.txt")
	actual_hash=$(sha256sum "$source_name")
	[ "$expected_hash" = "${actual_hash%% *}" ] || fail "Checksum mismatch for $source_name"
done

set --
for variant in x86_64 minimal-x86_64 aarch64 minimal-aarch64 x86_64-debug
do
	case $variant in
		minimal-*) source_name="Geeqie-minimal-latest-${variant#minimal-}.AppImage" ;;
		*) source_name="Geeqie-latest-$variant.AppImage" ;;
	esac
	new_name="Geeqie-$version-$variant.AppImage"
	mv "$source_name" "$new_name"
	strip_appimage_update_information "$new_name"
	chmod +x "$new_name"
	# The old checksum covers the continuous image, before clearing update data.
	# Replace it with a record describing the actual stable release asset.
	{
		printf 'Geeqie stable AppImage\n'
		awk '/^Commit: /' "$source_name.build-info.txt"
		awk '/^Build type: /' "$source_name.build-info.txt"
		printf 'Release tag: %s\nRelease commit: %s\nAutomatic updates: disabled\n' "$latest_tag" "$release_commit"
		sha256sum "$new_name"
	} > "$new_name.build-info.txt"
	rm "$source_name.build-info.txt"
	set -- "$@" "$tmp_dir/$new_name" "$tmp_dir/$new_name.build-info.txt"
done

printf '\nPrepared AppImages in %s\n' "$tmp_dir"
if [ "$upload" = true ]
then
	gh release upload "$latest_tag" --repo BestImageViewer/geeqie "$@"
else
	printf 'Nothing uploaded. After reviewing, upload these exact files with:\n'
	printf "gh release upload '%s' --repo BestImageViewer/geeqie" "$latest_tag"
	for asset in "$@"
	do
		printf " '%s'" "$asset"
	done
	printf '\n'
fi
