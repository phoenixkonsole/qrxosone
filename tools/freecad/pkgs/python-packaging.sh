# packaging 24.2 (pure Python; BIM compares versions with it)
rm -rf "$FC_STAGE/lib/python3.13/site-packages/packaging"
mkdir -p "$FC_STAGE/lib/python3.13/site-packages"
cp -r "$S/src/packaging" "$FC_STAGE/lib/python3.13/site-packages/packaging"
