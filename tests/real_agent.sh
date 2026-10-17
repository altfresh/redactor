#!/usr/bin/env bash
# Runs the opt-in contract test against the real Claude Code ACP adapter
# (tests/test_real_agent.cpp). Costs a few cents of Haiku, needs network and a
# `claude` login.
#
#   tests/real_agent.sh [build-dir]
#   REDACTOR_AGENT_PACKAGE=@agentclientprotocol/claude-agent-acp@0.91.0 tests/real_agent.sh
#
# npx gets a scratch cache under <build-dir>/real-agent/, never ~/.npm.
# CLAUDE_CONFIG_DIR only points at the existing login; nothing there is changed.
set -euo pipefail

build="$(cd "${1:-build}" && pwd)"
work="$build/real-agent"
mkdir -p "$work/npm-cache"

export REDACTOR_REAL_AGENT=1
export REDACTOR_REAL_AGENT_DIR="$work"
export npm_config_cache="$work/npm-cache"
export CLAUDE_CONFIG_DIR="${CLAUDE_CONFIG_DIR:-$HOME/.claude}"

cd "$build"
# The first run downloads the package: allow more than the default timeout,
# and show the [real-agent] progress lines.
exec ./unit_tests --test=test_real_agent_contract --timeout=900 --verbose
