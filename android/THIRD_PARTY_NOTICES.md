# Third-party notices for the Android build of RadialCommandMod

## BedrockTools

The signature scanner and the byte patterns in `src/Signatures.cpp`, the packet and player layouts in
`src/GameLink.cpp` and the way `ClientInstance::update` is hooked are adapted from BedrockTools
(https://github.com/QYCottage/BedrockTools).

MIT License

Copyright (c) 2026 RadiantByte

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## LeviLamina

The order of the virtual functions of ClientInstance, Level and PacketSender and the members of GameConnectionInfo
were read from the LeviLamina headers (https://github.com/LiteLDev/LeviLamina). No LeviLamina code is included.

## preloader-android

The mod is loaded through preloader-android (https://github.com/LiteLDev/preloader-android),
whose API declarations are used at build time. Neither the SDK headers nor the preloader binary are redistributed. No licence file was found in that repository when this
build was prepared.

## Android NDK

The ARM64 build links the C++ runtime statically. See NOTICE.toolchain in the package
for the NDK toolchain notices. The package does not include libpreloader.so.

## JSON for Modern C++

Copyright (c) 2013-2025 Niels Lohmann. MIT License (the same terms as printed above).

## {fmt}

Used by the preloader SDK headers at build time.

Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
