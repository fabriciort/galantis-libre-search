# Replaces @VARIABLE@ in a file that is made during the build:
# cmake -DINPUT=.. -DOUTPUT=.. -DGALANTIS_SEARCH_PRODUCT=.. -DGALANTIS_SEARCH_PACKAGE=.. -P expand.cmake
configure_file(${INPUT} ${OUTPUT} @ONLY)
