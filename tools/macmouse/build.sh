#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds TRMouse beside this script. Needs Xcode or its command line tools (xcode-select --install).
set -e
cd "$(dirname "$0")"
swiftc -O -swift-version 5 -o TRMouse TRMouse.swift
echo "Built $(pwd)/TRMouse"
