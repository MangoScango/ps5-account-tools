# PS5 Account Tools
![](/screenshot.png)

Simple payload that opens a webserver on port 6769 to manage your local PS5 accounts. Handles offline activation and fake PSN sign in all at once to allow access to content artificially gated behind PSN login, like Remote Play. Allows changing your local profiles avatar.

# Regarding Remote Play

For remote play via Chiaki or Px Play, take note of the Account ID for each application after activation & fake sign-in. Then, reboot your console. You will be able to pair your remote play client by navigating to the system settings like normal. Please note that if you have not blocked access to PSN, the OS may realize you are not actually signed in and lock you out of these settings. If this occurs, block PSN via [nanoDNS](https://github.com/drakmor/nanoDNS) or similar means, then reboot the console. You should not need to repeat offline activation or fake sign in.

# Firmware 14.x (incl. 14.20 / 14.40 / 14.42)

If you load the payload on a console running firmware 14.x and **nothing happens**
(no web server comes up, no error), the ELF was almost certainly built against a
`crt1.o` compiled with a too-new clang (the pre-built `crt1.o` in the SDK release
ZIP is clang-22). On 14.x its `__kernel_init` fails to discover the kernel
offsets, so the runtime linker can't resolve the GOT and the payload crashes
before `main()`.

The fix is to build `crt1.o` from `ps5-payload-dev/sdk` **source with clang-18**
and drop it into your installed SDK, then rebuild:

```sh
./scripts/fix-crt1.sh                # uses $PS5_PAYLOAD_SDK or ~/ps5-payload-sdk
# or: ./scripts/fix-crt1.sh /path/to/ps5-payload-sdk
make clean && make
```

Background:
- SDK issue #96 — <https://github.com/ps5-payload-dev/sdk/issues/96>
- Build guide — <https://github.com/0iy/ps5-14.23-build-guide>

> Note that firmware 14.40 and 14.42 share the same kernel offsets (see
> `crt/kernel.c` in the SDK), so a clang-18 `crt1.o` covers both.

# Special Thanks
[soniciso/elf-arsenal](https://git.etawen.dev/soniciso/elf-arsenal) Foundation payload was built on

[ps5-payload-dev/offact](https://github.com/ps5-payload-dev/offact) Original Offline Activation Technique

[earthonion/np-fake-signin](https://github.com/earthonion/np-fake-signin) Original Fake Sign-In Technique
