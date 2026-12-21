# Keep the base image aligned with this repository's serial-console profile.
IMAGE_FEATURES += "empty-root-password allow-empty-password allow-root-login post-install-logging"
IMAGE_FSTYPES += "wic.bz2"
