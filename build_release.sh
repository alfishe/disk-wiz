#!/bin/bash
set -e

echo "Installing webapp dependencies..."
cd shells/webapp && npm install && cd ../..

echo "Installing Tauri dependencies and building..."
cd shells/tauri && npm install
npm run build

echo "Build complete! Installers are in shells/tauri/src-tauri/target/release/bundle/"
