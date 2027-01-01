#
# The Linux app in analyze/, started at boot. What it does with the data is set on the front
# panel ("Linux out").
#

SUMMARY = "Receives the data from the FPGA"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

# The sources are not copied here. mailbox.h is shared with the R5 app.
REPO_ROOT = "${THISDIR}/../../../../.."
FILESEXTRAPATHS:prepend := "${REPO_ROOT}/analyze:${REPO_ROOT}/vitis/control/src:"

SRC_URI = "file://analyse.cpp \
           file://record.cpp \
           file://record.h \
           file://tcp.cpp \
           file://tcp.h \
           file://mailbox.h \
           file://analyze.service \
          "

S = "${WORKDIR}"

inherit systemd

SYSTEMD_PACKAGES = "${PN}"
SYSTEMD_SERVICE:${PN} = "analyze.service"

do_compile() {
    ${CXX} ${CPPFLAGS} ${CXXFLAGS} -std=c++20 ${LDFLAGS} -o analyze analyse.cpp record.cpp tcp.cpp
}

do_install() {
    install -d ${D}${bindir}
    install -m 0755 analyze ${D}${bindir}
    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/analyze.service ${D}${systemd_system_unitdir}
}
