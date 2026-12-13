QT += quick quickcontrols2 concurrent testlib
CONFIG += c++14 console
CONFIG -= app_bundle
win32-msvc*: QMAKE_CXXFLAGS += /utf-8

include(../AutoPySources.pri)
SOURCES += AutoPyIntegration.cpp
DISTFILES += ServerIdCommandFixture.cs
