# Installed by name so QEMU can exercise the same image as make run.
RAW_PROBES := fault badptr fpu io df textwrite
PROBES := $(RAW_PROBES) fdtest spin spawn spawn_badarg multi gui_security \
          surfaceprobe actionsprobe stream libprobe libtamper chainprobe \
          chainopen chainclose tlsprobe gdprobe gd_consumer_probe versionprobe \
          versionopen largeprobe
PROBE_ELFS := $(addprefix $(STAGE)/,$(addsuffix .elf,$(PROBES)))

# Loader fixtures cover both hash formats, transitive dependencies, TLS
# models, symbol versions and an object larger than the page cache.
FIXTURES := state chain tls rt gd consumer versioned versionconsumer large
PROBE_LIBS := $(addprefix $(SHARED)/libciel,$(addsuffix .so,$(FIXTURES)))
FIXTURE_OBJ := $(USER_OBJ)/pic/tests/userspace/lib

$(FIXTURE_OBJ)/tls.o: USER_CFLAGS += -ftls-model=initial-exec
$(SHARED)/libcielstate.so: $(FIXTURE_OBJ)/state.o
$(SHARED)/libcielchain.so: private HASH_STYLE := sysv
$(SHARED)/libcielchain.so: $(FIXTURE_OBJ)/chain.o $(SHARED)/libcielstate.so
$(SHARED)/libcieltls.so: $(FIXTURE_OBJ)/tls.o
$(SHARED)/libcielrt.so: $(FIXTURE_OBJ)/tls_runtime.o
$(SHARED)/libcielgd.so: $(FIXTURE_OBJ)/gd.o $(SHARED)/libcielrt.so
$(SHARED)/libcielconsumer.so: $(FIXTURE_OBJ)/gd_consumer.o \
                             $(SHARED)/libcielgd.so $(SHARED)/libcielrt.so
$(SHARED)/libcielversioned.so: $(FIXTURE_OBJ)/versioned.o tests/userspace/lib/versioned.map
$(SHARED)/libcielversionconsumer.so: $(FIXTURE_OBJ)/version_consumer.o \
                                    $(SHARED)/libcielversioned.so
$(SHARED)/libciellarge.so: $(FIXTURE_OBJ)/large.o

$(STAGE)/chainprobe.elf: $(SHARED)/libcielchain.so
$(STAGE)/versionprobe.elf: $(SHARED)/libcielversioned.so
