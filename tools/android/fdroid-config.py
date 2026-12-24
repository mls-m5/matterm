"""The config.yml of matterm's own F-Droid repository, for `fdroid update` in the release workflow
(.github/workflows/release.yml). The passwords are not written into it: fdroidserver reads them
from the environment ({env: NAME}).
  fdroid-config.py KEYSTORE PAGES_URL > config.yml"""
import os
import sys

keystore, pages = sys.argv[1], sys.argv[2].rstrip("/")
print(f"""repo_url: {pages}/fdroid/repo
repo_name: matterm
repo_description: >-
  matterm's own F-Droid repository: the phone app of matterm, a terminal whose terminals live
  on your computer and come back after the phone slept. Built from the tags of
  https://github.com/mls-m5/matterm by its release workflow.
archive_older: 3
keystore: {keystore}
repo_keyalias: {os.environ.get("MATTERM_KEY_ALIAS") or "matterm"}
keystorepass: {{env: MATTERM_KEYSTORE_PASSWORD}}
keypass: {{env: MATTERM_KEYSTORE_PASSWORD}}
""")
