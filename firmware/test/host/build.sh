#!/bin/sh
# Bouwt de host-tests van de beeldverwerking en het rooster (na `pio pkg install` voor de JPEGDEC-bron).
cd "$(dirname "$0")/../.."
J=.pio/libdeps/ee02_13in3/JPEGDEC/src
g++ -O2 -std=c++17 -D__LINUX__ -Isrc -I$J test/host/imaging_test.cpp src/imaging.cpp $J/JPEGDEC.cpp \
    -o test/host/imaging_test
g++ -O1 -std=c++17 -Itest/host/stub -Isrc test/host/schedule_test.cpp src/schedule.cpp -o test/host/schedule_test &&
    test/host/schedule_test
