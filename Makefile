# Makefile wrapper that forwards to the canonical PowerShell build script.

CONFIG ?= Debug
GENERATOR ?= auto
PWsh ?= pwsh
SCRIPT := ./make.ps1

.PHONY: all configure build clean rebuild debug release vcpkg-config install \
	test test-hydra update-hydra-golden \
	run-triangle run-mesh run-mesh-direct run-mesh-indirect run-gpu-culling run-deferred help

all: build

configure:
	$(PWsh) -File $(SCRIPT) configure -Config $(CONFIG) -Generator $(GENERATOR)

build:
	$(PWsh) -File $(SCRIPT) build -Config $(CONFIG) -Generator $(GENERATOR)

clean:
	$(PWsh) -File $(SCRIPT) clean -Config $(CONFIG) -Generator $(GENERATOR)

rebuild:
	$(PWsh) -File $(SCRIPT) rebuild -Config $(CONFIG) -Generator $(GENERATOR)

debug:
	$(PWsh) -File $(SCRIPT) debug -Generator $(GENERATOR)

release:
	$(PWsh) -File $(SCRIPT) release -Generator $(GENERATOR)

vcpkg-config:
	$(PWsh) -File $(SCRIPT) vcpkg-config -Config $(CONFIG) -Generator $(GENERATOR)

install:
	$(PWsh) -File $(SCRIPT) install -Config $(CONFIG) -Generator $(GENERATOR)

test:
	$(PWsh) -File $(SCRIPT) test -Config $(CONFIG) -Generator $(GENERATOR)

test-hydra:
	$(PWsh) -File $(SCRIPT) test-hydra -Config $(CONFIG) -Generator $(GENERATOR)

update-hydra-golden:
	$(PWsh) -File $(SCRIPT) update-hydra-golden -Config $(CONFIG) -Generator $(GENERATOR)

run-triangle:
	$(PWsh) -File $(SCRIPT) run-triangle -Config $(CONFIG) -Generator $(GENERATOR)

run-mesh:
	$(PWsh) -File $(SCRIPT) run-mesh -Config $(CONFIG) -Generator $(GENERATOR)

run-mesh-direct:
	$(PWsh) -File $(SCRIPT) run-mesh-direct -Config $(CONFIG) -Generator $(GENERATOR)

run-mesh-indirect:
	$(PWsh) -File $(SCRIPT) run-mesh-indirect -Config $(CONFIG) -Generator $(GENERATOR)

run-gpu-culling:
	$(PWsh) -File $(SCRIPT) run-gpu-culling -Config $(CONFIG) -Generator $(GENERATOR)

run-deferred:
	$(PWsh) -File $(SCRIPT) run-deferred -Config $(CONFIG) -Generator $(GENERATOR)

help:
	@echo "WHAZABI Renderer build targets"
	@echo "  make build                - Forward to make.ps1 build"
	@echo "  make test                 - Forward to make.ps1 test"
	@echo "  make test-hydra           - Forward to make.ps1 test-hydra"
	@echo "  make update-hydra-golden  - Forward to make.ps1 update-hydra-golden"
	@echo ""
	@echo "Configuration"
	@echo "  CONFIG=Debug|Release      - Build configuration (default: Debug)"
	@echo "  GENERATOR=auto|vs|ninja|nmake"
	@echo "  PWsh=pwsh                 - PowerShell executable to use"
