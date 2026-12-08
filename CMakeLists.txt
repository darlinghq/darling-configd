add_subdirectory(SystemConfiguration.fproj)

project(system_configuration)

set(DYLIB_INSTALL_NAME "/usr/lib/system/libsystem_configuration.dylib")
set(DYLIB_COMPAT_VERSION "1.0.0")
set(DYLIB_CURRENT_VERSION "1109.140.1")

add_definitions(-DPRIVATE)

include_directories(
    config-agent-info
    dnsinfo
    libSystemConfiguration
    nwi
    Plugins/IPMonitor
)

add_darling_library(system_configuration    
    # dnsinfo/dnsinfo_copy.c
    nwi/network_information.c
    libSystemConfiguration/libSystemConfiguration_client.c
    config-agent-info/config_agent_info.c

    # Our implementation of dnsinfo only parses the 
    # /etc/resolv.conf file.
    darling/src/dnsinfo/dnsinfo.c
)

make_fat(system_configuration)
target_link_libraries(system_configuration 
    PRIVATE
        libdispatch_shared
        system_asl
        system_blocks
        system_c
        system_malloc
        system_notify
        platform
        system_pthread
        system_trace
        xpc

        system_dyld
)

install(TARGETS system_configuration DESTINATION libexec/darling/usr/lib/system)

# The ppc slice (opt-in, see cmake/darling_ppc.cmake) has the DNS configuration that libresolv reads
# (dns_configuration_copy and the functions with it). The network information and configuration agent
# clients talk to their servers over XPC with Blocks, which the ppc slice does not have.
if (DARLING_PPC)
	darling_ppc_library(system_configuration
		SOURCES darling/src/dnsinfo/dnsinfo.c
		DEFINITIONS -DPRIVATE=1
		INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/dnsinfo
		OUTPUT_NAME libsystem_configuration.dylib
		INSTALL_NAME ${DYLIB_INSTALL_NAME}
		COMPATIBILITY_VERSION ${DYLIB_COMPAT_VERSION}
		CURRENT_VERSION ${DYLIB_CURRENT_VERSION}
		ALLOW_UNDEFINED)
	darling_ppc_merge(system_configuration system_configuration)
endif ()
