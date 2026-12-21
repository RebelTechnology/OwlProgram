BUILDROOT ?= .

POW_PRECISION = 6
LOG_PRECISION = 8

tables: $(BUILDROOT)/Libraries/owl-dsp/src/FastPowTable.h $(BUILDROOT)/Libraries/owl-dsp/src/FastLogTable.h

$(BUILDROOT)/Tools/mkpow: Libraries/owl-dsp/src/fastpow.h Libraries/owl-dsp/src/fastpow.c Tools/MakePowTable.c
	$(CC) $? -o $@ -lm

$(BUILDROOT)/Libraries/owl-dsp/src/FastPowTable.h: $(BUILDROOT)/Tools/mkpow
	$(BUILDROOT)/Tools/mkpow $(POW_PRECISION) > $@

$(BUILDROOT)/Tools/mklog: Libraries/owl-dsp/src/fastlog.h Libraries/owl-dsp/src/fastlog.c Tools/MakeLogTable.c
	$(CC) $? -o $@ -lm

$(BUILDROOT)/Libraries/owl-dsp/src/FastLogTable.h: $(BUILDROOT)/Tools/mklog
	$(BUILDROOT)/Tools/mklog $(LOG_PRECISION) > $@

clean:
	rm -f $(BUILDROOT)/Tools/mkpow $(BUILDROOT)/Tools/mklog $(BUILDROOT)/Libraries/owl-dsp/src/FastPowTable.h $(BUILDROOT)/Libraries/owl-dsp/src/FastLogTable.h
