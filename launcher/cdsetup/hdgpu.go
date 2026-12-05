package main

import (
	"context"
	"os"
	"os/exec"
	"time"
	"unsafe"

	"github.com/ebitengine/purego"
)

// Only the header of VkPhysicalDeviceProperties is needed. Leave space for
// the limits and sparse properties that the driver also writes.
type vulkanGPUProperties struct {
	apiVersion, driverVersion, vendorID, deviceID, deviceType uint32
	name                                                      [256]byte
	uuid                                                      [16]byte
	remaining                                                 [128]uint64
}

func discreteVulkanGPU() bool {
	find, closeLibrary := openVulkan()
	if find == nil {
		return false
	}
	defer closeLibrary()

	var create func(*vulkanInstanceInfo, unsafe.Pointer, *uintptr) int32
	var destroy func(uintptr, unsafe.Pointer)
	var enumerate func(uintptr, *uint32, *uintptr) int32
	var properties func(uintptr, *vulkanGPUProperties)
	for _, symbol := range []struct {
		name     string
		function any
	}{
		{"vkCreateInstance", &create}, {"vkDestroyInstance", &destroy},
		{"vkEnumeratePhysicalDevices", &enumerate}, {"vkGetPhysicalDeviceProperties", &properties},
	} {
		address := find(symbol.name)
		if address == 0 {
			return false
		}
		purego.RegisterFunc(symbol.function, address)
	}

	var instance uintptr
	if create(&vulkanInstanceInfo{structureType: 1}, nil, &instance) != 0 {
		return false
	}
	defer destroy(instance, nil)
	var count uint32
	if enumerate(instance, &count, nil) != 0 || count == 0 || count > 64 {
		return false
	}
	devices := make([]uintptr, count)
	if enumerate(instance, &count, &devices[0]) != 0 {
		return false
	}
	for _, device := range devices[:count] {
		var props vulkanGPUProperties
		properties(device, &props)
		const discreteGPU = 2
		if props.deviceType == discreteGPU && props.apiVersion >= (1<<22|1<<12) {
			return true
		}
	}
	return false
}

// VkInstanceCreateInfo, for the 64-bit Linux and Windows installer binaries.
type vulkanInstanceInfo struct {
	structureType  uint32
	next           unsafe.Pointer
	flags          uint32
	application    unsafe.Pointer
	layerCount     uint32
	layerNames     unsafe.Pointer
	extensionCount uint32
	extensionNames unsafe.Pointer
}

func preferredHDMethod() string {
	exe, err := os.Executable()
	if err == nil {
		// In case a broken ICD crashes or hangs, isolate it from the installer.
		ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		cmd := exec.CommandContext(ctx, exe, "--probe-hd-gpu")
		configureHDEngine(cmd)
		if cmd.Run() == nil {
			return "vulkan"
		}
	}
	return "cpu"
}
