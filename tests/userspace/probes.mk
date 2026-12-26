# Test archive only.
RAW_PROBES := fault badptr fpu io df textwrite
PROBES := $(RAW_PROBES) fdtest spin spawn spawn_badarg multi gui_security \
          surfaceprobe actionsprobe stream libprobe libtamper chainprobe \
          chainopen chainclose tlsprobe gdprobe gd_consumer_probe versionprobe \
          versionopen largeprobe bundleprobe profileprobe
PROBE_ELFS := $(addprefix $(TEST_STAGE)/,$(addsuffix .elf,$(PROBES)))

# Loader fixtures cover both hash formats, transitive dependencies, TLS
# models, symbol versions and an object larger than the page cache.
FIXTURES := state chain tls rt gd consumer versioned versionconsumer large
PROBE_LIBS := $(addprefix $(TEST_LIB)/libciel,$(addsuffix .so,$(FIXTURES)))
FIXTURE_OBJ := $(USER_OBJ)/pic/tests/userspace/lib

$(FIXTURE_OBJ)/tls.o: USER_CFLAGS += -ftls-model=initial-exec
$(TEST_LIB)/libcielstate.so: $(FIXTURE_OBJ)/state.o
$(TEST_LIB)/libcielchain.so: private HASH_STYLE := sysv
$(TEST_LIB)/libcielchain.so: $(FIXTURE_OBJ)/chain.o $(TEST_LIB)/libcielstate.so
$(TEST_LIB)/libcieltls.so: $(FIXTURE_OBJ)/tls.o
$(TEST_LIB)/libcielrt.so: $(FIXTURE_OBJ)/tls_runtime.o
$(TEST_LIB)/libcielgd.so: $(FIXTURE_OBJ)/gd.o $(TEST_LIB)/libcielrt.so
$(TEST_LIB)/libcielconsumer.so: $(FIXTURE_OBJ)/gd_consumer.o \
                             $(TEST_LIB)/libcielgd.so $(TEST_LIB)/libcielrt.so
$(TEST_LIB)/libcielversioned.so: $(FIXTURE_OBJ)/versioned.o tests/userspace/lib/versioned.map
$(TEST_LIB)/libcielversionconsumer.so: $(FIXTURE_OBJ)/version_consumer.o \
                                    $(TEST_LIB)/libcielversioned.so
$(TEST_LIB)/libciellarge.so: $(FIXTURE_OBJ)/large.o

$(TEST_STAGE)/chainprobe.elf: $(TEST_LIB)/libcielchain.so
$(TEST_STAGE)/versionprobe.elf: $(TEST_LIB)/libcielversioned.so
