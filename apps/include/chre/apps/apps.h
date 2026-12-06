/*
 * Copyright (C) 2017 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef CHRE_APPS_APPS_H_
#define CHRE_APPS_APPS_H_

#include "chre/core/nanoapp.h"
#include "chre/util/unique_ptr.h"

namespace chre {

UniquePtr<Nanoapp> initializeStaticNanoappAshWorld();
UniquePtr<Nanoapp> initializeStaticNanoappAudioWorld();
UniquePtr<Nanoapp> initializeStaticNanoappBleWorld();
UniquePtr<Nanoapp> initializeStaticNanoappDebugDumpWorld();
UniquePtr<Nanoapp> initializeStaticNanoappGnssWorld();
UniquePtr<Nanoapp> initializeStaticNanoappHelloWorld();
UniquePtr<Nanoapp> initializeStaticNanoappHostAwakeWorld();
UniquePtr<Nanoapp> initializeStaticNanoappMessageWorld();
UniquePtr<Nanoapp> initializeStaticNanoappPowerTest();
UniquePtr<Nanoapp> initializeStaticNanoappSensorWorld();
UniquePtr<Nanoapp> initializeStaticNanoappSpammer();
UniquePtr<Nanoapp> initializeStaticNanoappTimerWorld();
UniquePtr<Nanoapp> initializeStaticNanoappUnloadTester();
UniquePtr<Nanoapp> initializeStaticNanoappWifiWorld();
UniquePtr<Nanoapp> initializeStaticNanoappWwanWorld();

// Test nanoapps
UniquePtr<Nanoapp> initializeStaticNanoappDoNothing();
UniquePtr<Nanoapp> initializeStaticNanoappBusyStartup();
UniquePtr<Nanoapp> initializeStaticNanoappEchoMessage();
UniquePtr<Nanoapp> initializeStaticNanoappFailStartup();
UniquePtr<Nanoapp> initializeStaticNanoappGeneralTest1();
UniquePtr<Nanoapp> initializeStaticNanoappGeneralTest2();
UniquePtr<Nanoapp> initializeStaticNanoappWhoAmI();

// Test nanoapps common
UniquePtr<Nanoapp> initializeStaticNanoappChreApiTest1();
UniquePtr<Nanoapp> initializeStaticNanoappChreApiTest2();
UniquePtr<Nanoapp> initializeStaticNanoappChreApiTestSensors();
UniquePtr<Nanoapp> initializeStaticNanoappChreAudioConcurrencyTest();
UniquePtr<Nanoapp> initializeStaticNanoappChreCrossValidatorSensor();
UniquePtr<Nanoapp> initializeStaticNanoappChreCrossValidatorWifi();
UniquePtr<Nanoapp> initializeStaticNanoappChreCrossValidatorWwan();
UniquePtr<Nanoapp> initializeStaticNanoappChreReliableMessageTest();
UniquePtr<Nanoapp> initializeStaticNanoappChreSettingsTest();
UniquePtr<Nanoapp> initializeStaticNanoappEndpointEchoTest();
UniquePtr<Nanoapp> initializeStaticNanoappEndpointEchoTestInitiator();
UniquePtr<Nanoapp> initializeStaticNanoappPermissionTest();
UniquePtr<Nanoapp> initializeStaticNanoappPingTest();
UniquePtr<Nanoapp> initializeStaticNanoappRpcServiceTest();

}  // namespace chre

#endif  // CHRE_APPS_APPS_H_
