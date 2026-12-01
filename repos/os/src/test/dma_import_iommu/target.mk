TARGET = test-platform_iommu

#
# The generic platform driver with the 'main.cc' of this directory, which
# adds an IOMMU made of software ('target.inc' looks up the sources in the
# directory of the target first).
#
include $(call select_from_repositories,src/driver/platform/target.inc)
