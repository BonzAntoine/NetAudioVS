#!/bin/bash
# Safe Mac <-> GitHub sync helper for NetAudioVS.
# Modes:
#   ./scripts/sync.sh pull                     Safe pull (--rebase --autostash)
#   ./scripts/sync.sh push [message]           Pull, commit all changes, and push
#   ./scripts/sync.sh auto [message]           Two-way sync (pull + commit/push if dirty)
#   ./scripts/sync.sh install-auto-pull [sec]  Install launchd background auto-pull (default 60s)
#   ./scripts/sync.sh install-auto-sync [sec]  Install launchd two-way auto-sync (default 120s)
#   ./scripts/sync.sh uninstall-auto-sync      Remove launchd background job
#   ./scripts/sync.sh status                   Show git & LaunchAgent status
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
label="org.netaudiovs.gitsync"
plist="$HOME/Library/LaunchAgents/$label.plist"
log_file="/tmp/netaudiovs-gitsync.log"
lock_dir="/tmp/netaudiovs-gitsync.lock"

acquire_lock() {
    if ! mkdir "$lock_dir" 2>/dev/null; then
        exit 0
    fi
    trap 'rmdir "$lock_dir" 2>/dev/null || true' EXIT
}

conflict_active() {
    local git_dir
    git_dir="$(git -C "$repo" rev-parse --git-dir)"
    [[ -d "$repo/$git_dir/rebase-merge" || -d "$repo/$git_dir/rebase-apply" || -f "$repo/$git_dir/MERGE_HEAD" ]] && return 0
    [[ -d "$git_dir/rebase-merge" || -d "$git_dir/rebase-apply" || -f "$git_dir/MERGE_HEAD" ]] && return 0
    return 1
}

ensure_git_identity() {
    if [[ -z "$(git -C "$repo" config user.name || true)" ]]; then
        git -C "$repo" config user.name "$(whoami)"
    fi
    if [[ -z "$(git -C "$repo" config user.email || true)" ]]; then
        git -C "$repo" config user.email "$(whoami)@$(hostname -s).local"
    fi
}

do_pull() {
    if conflict_active; then
        echo "[$(date '+%H:%M:%S')] skipped pull: git rebase/merge in progress" >&2
        return 1
    fi
    local branch
    branch="$(git -C "$repo" rev-parse --abbrev-ref HEAD)"
    git -C "$repo" pull --rebase --autostash origin "$branch"
}

do_push() {
    local msg="${1:-sync ($(hostname -s)): update}"
    ensure_git_identity
    do_pull
    if [[ -n "$(git -C "$repo" status --porcelain)" ]]; then
        git -C "$repo" add -A
        git -C "$repo" commit -m "$msg"
    fi
    local branch
    branch="$(git -C "$repo" rev-parse --abbrev-ref HEAD)"
    git -C "$repo" push origin "$branch"
}

install_agent() {
    local mode="$1"
    local interval="$2"
    mkdir -p "$HOME/Library/LaunchAgents"
    cat > "$plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$label</string>
    <key>ProgramArguments</key>
    <array>
        <string>/bin/bash</string>
        <string>$repo/scripts/sync.sh</string>
        <string>$mode</string>
    </array>
    <key>EnvironmentVariables</key>
    <dict>
        <key>PATH</key>
        <string>/usr/local/bin:/opt/homebrew/bin:/usr/bin:/bin</string>
    </dict>
    <key>StartInterval</key>
    <integer>$interval</integer>
    <key>RunAtLoad</key>
    <true/>
    <key>StandardOutPath</key>
    <string>$log_file</string>
    <key>StandardErrorPath</key>
    <string>$log_file</string>
</dict>
</plist>
EOF
    launchctl bootout "gui/$(id -u)/$label" 2>/dev/null || launchctl unload "$plist" 2>/dev/null || true
    launchctl bootstrap "gui/$(id -u)" "$plist" 2>/dev/null || launchctl load "$plist"
    echo "Installed LaunchAgent ($mode every ${interval}s): $plist"
    echo "Log: $log_file"
}

uninstall_agent() {
    launchctl bootout "gui/$(id -u)/$label" 2>/dev/null || launchctl unload "$plist" 2>/dev/null || true
    rm -f "$plist"
    echo "Removed LaunchAgent $label"
}

cmd="${1:-status}"
shift || true

case "$cmd" in
    pull)
        acquire_lock
        do_pull
        ;;
    push)
        acquire_lock
        do_push "${1:-}"
        ;;
    auto)
        acquire_lock
        ensure_git_identity
        do_pull
        if [[ -n "$(git -C "$repo" status --porcelain)" ]]; then
            git -C "$repo" add -A
            git -C "$repo" commit -m "${1:-auto-sync ($(hostname -s))}"
            branch="$(git -C "$repo" rev-parse --abbrev-ref HEAD)"
            git -C "$repo" push origin "$branch"
        fi
        ;;
    install-auto-pull)
        install_agent "pull" "${1:-60}"
        ;;
    install-auto-sync)
        install_agent "auto" "${1:-120}"
        ;;
    uninstall-auto-sync)
        uninstall_agent
        ;;
    status)
        git -C "$repo" status -sb
        if [[ -f "$plist" ]]; then
            echo "LaunchAgent: installed ($plist)"
        else
            echo "LaunchAgent: not installed"
        fi
        ;;
    *)
        echo "Usage: $0 {pull|push [msg]|auto [msg]|install-auto-pull [sec]|install-auto-sync [sec]|uninstall-auto-sync|status}" >&2
        exit 2
        ;;
esac
