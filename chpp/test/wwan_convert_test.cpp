/*
 * Copyright (C) 2020 The Android Open Source Project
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

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <stddef.h>

#include <string.h>

#include "chpp/app.h"
#include "chpp/clients/wwan.h"
#include "chpp/common/wwan.h"
#include "chpp/common/wwan_types.h"
#include "chpp/memory.h"
#include "chre/pal/system.h"
#include "chre/pal/wwan.h"

namespace {

// clang-format off
const chreWwanCellInfo kChreCells[] = {
  {
    .timeStamp = 1234,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_LTE,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_MODEM,
    .registered = 1,
    .reserved = 111,  // ignored
    .CellInfo = {
      .lte = {
        .cellIdentityLte = {
          .mcc = 777,
          .mnc = 888,
          .ci = 4321,
          .pci = 333,
          .tac = 9876,
          .earfcn = 5432,
        },
        .signalStrengthLte = {
          .signalStrength = 27,
          .rsrp = 96,
          .rsrq = 18,
          .rssnr = 157,
          .cqi = 13,
          .timingAdvance = INT32_MAX,
        }
      }
    }
  },
  {
    .timeStamp = 1235,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_WCDMA,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_ANTENNA,
    .registered = 0,
    .CellInfo = {
      .wcdma = {
        .cellIdentityWcdma = {
          .mcc = 123,
          .mnc = 456,
          .lac = 789,
          .cid = 012,
          .psc = 345,
          .uarfcn = 678,
        },
        .signalStrengthWcdma = {
          .signalStrength = 99,
          .bitErrorRate = INT32_MAX,
        }
      }
    }
  },
};
const chreWwanCellInfoResult kChreResultOneCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .cells = kChreCells,
};
const chreWwanCellInfoResult kChreResultTwoCell = {
  .errorCode = 0,
  .cellInfoCount = 2,
  .cells = kChreCells,
};
const chreWwanCellInfo kChreNrCells[] = {
  {
    .timeStamp = 1236,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_NR,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_MODEM,
    .registered = 1,
    .reserved = 0,
    .CellInfo = {
      .nr = {
        .cellIdentityNr = {
          .mcc = 123,
          .mnc = 456,
          .nci0 = 789,
          .nci1 = 101,
          .pci = 123,
          .tac = 456,
          .nrarfcn = 789,
        },
        .signalStrengthNr = {
          .ssRsrp = 1,
          .ssRsrq = 2,
          .ssSinr = 3,
          .csiRsrp = 4,
          .csiRsrq = 5,
          .csiSinr = 6,
        }
      }
    }
  }
};
const chreWwanExtCellInfo kChreExtNrCells[] = {
  {
    .extCellInfo = {
       .nr = {
          .timingAdvanceMicros = 1234,
       }
    }
  }
};
const chreWwanCellInfoResult kChreResultNrCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreNrCells,
  .extCellInfo = kChreExtNrCells,
};

const chreWwanCellInfo kChreGsmCells[] = {
  {
    .timeStamp = 1001,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_GSM,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_MODEM,
    .registered = 1,
    .reserved = 0,
    .CellInfo = {
      .gsm = {
        .cellIdentityGsm = {
          .mcc = 123,
          .mnc = 456,
          .lac = 789,
          .cid = 1011,
          .arfcn = 1213,
          .bsic = 42,
          .reserved = {0, 0, 0},
        },
        .signalStrengthGsm = {
          .signalStrength = 10,
          .bitErrorRate = 2,
          .timingAdvance = 15,
        }
      }
    }
  }
};
const chreWwanExtCellInfo kChreExtGsmCells[] = {
  {
    .extCellInfo = {
      .reserved = {0, 0},
    }
  }
};
const chreWwanCellInfoResult kChreResultGsmCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreGsmCells,
  .extCellInfo = kChreExtGsmCells,
};

const chreWwanCellInfo kChreCdmaCells[] = {
  {
    .timeStamp = 1002,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_CDMA,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_ANTENNA,
    .registered = 0,
    .reserved = 0,
    .CellInfo = {
      .cdma = {
        .cellIdentityCdma = {
          .networkId = 1,
          .systemId = 2,
          .basestationId = 3,
          .longitude = 4,
          .latitude = 5,
        },
        .signalStrengthCdma = {
          .dbm = 80,
          .ecio = 100,
        },
        .signalStrengthEvdo = {
          .dbm = 75,
          .ecio = 90,
          .signalNoiseRatio = 5,
        }
      }
    }
  }
};
const chreWwanExtCellInfo kChreExtCdmaCells[] = {
  {
    .extCellInfo = {
      .reserved = {0, 0},
    }
  }
};
const chreWwanCellInfoResult kChreResultCdmaCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreCdmaCells,
  .extCellInfo = kChreExtCdmaCells,
};

const chreWwanCellInfo kChreTdscdmaCells[] = {
  {
    .timeStamp = 1005,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_TD_SCDMA,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_MODEM,
    .registered = 1,
    .reserved = 0,
    .CellInfo = {
      .tdscdma = {
        .cellIdentityTdscdma = {
          .mcc = 444,
          .mnc = 555,
          .lac = 666,
          .cid = 777,
          .cpid = 88,
        },
        .signalStrengthTdscdma = {
          .rscp = 60,
        }
      }
    }
  }
};
const chreWwanExtCellInfo kChreExtTdscdmaCells[] = {
  {
    .extCellInfo = {
      .reserved = {0, 0},
    }
  }
};
const chreWwanCellInfoResult kChreResultTdscdmaCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreTdscdmaCells,
  .extCellInfo = kChreExtTdscdmaCells,
};

const chreWwanCellInfo kChreWcdmaSingleCells[] = {
  {
    .timeStamp = 1004,
    .cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_WCDMA,
    .timeStampType = CHRE_WWAN_CELL_TIMESTAMP_TYPE_ANTENNA,
    .registered = 0,
    .reserved = 0,
    .CellInfo = {
      .wcdma = {
        .cellIdentityWcdma = {
          .mcc = 123,
          .mnc = 456,
          .lac = 789,
          .cid = 12,
          .psc = 345,
          .uarfcn = 678,
        },
        .signalStrengthWcdma = {
          .signalStrength = 99,
          .bitErrorRate = 3,
        }
      }
    }
  }
};
const chreWwanExtCellInfo kChreExtWcdmaCells[] = {
  {
    .extCellInfo = {
      .reserved = {0, 0},
    }
  }
};
const chreWwanCellInfoResult kChreResultWcdmaSingleCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreWcdmaSingleCells,
  .extCellInfo = kChreExtWcdmaCells,
};

const chreWwanExtCellInfo kChreExtLteCells[] = {
  {
    .extCellInfo = {
      .reserved = {0, 0},
    }
  }
};
const chreWwanCellInfoResult kChreResultLteCell = {
  .errorCode = 0,
  .cellInfoCount = 1,
  .reserved = 0,
  .cookie = nullptr,
  .cells = kChreCells,
  .extCellInfo = kChreExtLteCells,
};
// clang-format on

void compareCellInfo(const chreWwanCellInfo *chre,
                     const ChppWwanCellInfo *chppIn) {
  // Local variable needed to avoid unaligned memory access.
  ChppWwanCellInfo chppLocal;
  memcpy(&chppLocal, chppIn, sizeof(ChppWwanCellInfo));
  const ChppWwanCellInfo *chpp = &chppLocal;

  EXPECT_EQ(chpp->timeStamp, chre->timeStamp);
  EXPECT_EQ(chpp->cellInfoType, chre->cellInfoType);
  EXPECT_EQ(chpp->timeStampType, chre->timeStampType);
  EXPECT_EQ(chpp->registered, chre->registered);

  switch (chpp->cellInfoType) {
    case CHRE_WWAN_CELL_INFO_TYPE_GSM:
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.mcc,
                chre->CellInfo.gsm.cellIdentityGsm.mcc);
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.mnc,
                chre->CellInfo.gsm.cellIdentityGsm.mnc);
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.lac,
                chre->CellInfo.gsm.cellIdentityGsm.lac);
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.cid,
                chre->CellInfo.gsm.cellIdentityGsm.cid);
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.arfcn,
                chre->CellInfo.gsm.cellIdentityGsm.arfcn);
      EXPECT_EQ(chpp->CellInfo.gsm.cellIdentityGsm.bsic,
                chre->CellInfo.gsm.cellIdentityGsm.bsic);

      EXPECT_EQ(chpp->CellInfo.gsm.signalStrengthGsm.signalStrength,
                chre->CellInfo.gsm.signalStrengthGsm.signalStrength);
      EXPECT_EQ(chpp->CellInfo.gsm.signalStrengthGsm.bitErrorRate,
                chre->CellInfo.gsm.signalStrengthGsm.bitErrorRate);
      EXPECT_EQ(chpp->CellInfo.gsm.signalStrengthGsm.timingAdvance,
                chre->CellInfo.gsm.signalStrengthGsm.timingAdvance);
      break;

    case CHRE_WWAN_CELL_INFO_TYPE_CDMA:
      EXPECT_EQ(chpp->CellInfo.cdma.cellIdentityCdma.networkId,
                chre->CellInfo.cdma.cellIdentityCdma.networkId);
      EXPECT_EQ(chpp->CellInfo.cdma.cellIdentityCdma.systemId,
                chre->CellInfo.cdma.cellIdentityCdma.systemId);
      EXPECT_EQ(chpp->CellInfo.cdma.cellIdentityCdma.basestationId,
                chre->CellInfo.cdma.cellIdentityCdma.basestationId);
      EXPECT_EQ(chpp->CellInfo.cdma.cellIdentityCdma.longitude,
                chre->CellInfo.cdma.cellIdentityCdma.longitude);
      EXPECT_EQ(chpp->CellInfo.cdma.cellIdentityCdma.latitude,
                chre->CellInfo.cdma.cellIdentityCdma.latitude);

      EXPECT_EQ(chpp->CellInfo.cdma.signalStrengthCdma.dbm,
                chre->CellInfo.cdma.signalStrengthCdma.dbm);
      EXPECT_EQ(chpp->CellInfo.cdma.signalStrengthCdma.ecio,
                chre->CellInfo.cdma.signalStrengthCdma.ecio);

      EXPECT_EQ(chpp->CellInfo.cdma.signalStrengthEvdo.dbm,
                chre->CellInfo.cdma.signalStrengthEvdo.dbm);
      EXPECT_EQ(chpp->CellInfo.cdma.signalStrengthEvdo.ecio,
                chre->CellInfo.cdma.signalStrengthEvdo.ecio);
      EXPECT_EQ(chpp->CellInfo.cdma.signalStrengthEvdo.signalNoiseRatio,
                chre->CellInfo.cdma.signalStrengthEvdo.signalNoiseRatio);
      break;

    case CHRE_WWAN_CELL_INFO_TYPE_LTE:
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.mcc,
                chre->CellInfo.lte.cellIdentityLte.mcc);
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.mnc,
                chre->CellInfo.lte.cellIdentityLte.mnc);
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.ci,
                chre->CellInfo.lte.cellIdentityLte.ci);
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.pci,
                chre->CellInfo.lte.cellIdentityLte.pci);
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.tac,
                chre->CellInfo.lte.cellIdentityLte.tac);
      EXPECT_EQ(chpp->CellInfo.lte.cellIdentityLte.earfcn,
                chre->CellInfo.lte.cellIdentityLte.earfcn);

      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.signalStrength,
                chre->CellInfo.lte.signalStrengthLte.signalStrength);
      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.rsrp,
                chre->CellInfo.lte.signalStrengthLte.rsrp);
      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.rsrq,
                chre->CellInfo.lte.signalStrengthLte.rsrq);
      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.rssnr,
                chre->CellInfo.lte.signalStrengthLte.rssnr);
      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.cqi,
                chre->CellInfo.lte.signalStrengthLte.cqi);
      EXPECT_EQ(chpp->CellInfo.lte.signalStrengthLte.timingAdvance,
                chre->CellInfo.lte.signalStrengthLte.timingAdvance);
      break;

    case CHRE_WWAN_CELL_INFO_TYPE_WCDMA:
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.mcc,
                chre->CellInfo.wcdma.cellIdentityWcdma.mcc);
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.mnc,
                chre->CellInfo.wcdma.cellIdentityWcdma.mnc);
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.lac,
                chre->CellInfo.wcdma.cellIdentityWcdma.lac);
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.cid,
                chre->CellInfo.wcdma.cellIdentityWcdma.cid);
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.psc,
                chre->CellInfo.wcdma.cellIdentityWcdma.psc);
      EXPECT_EQ(chpp->CellInfo.wcdma.cellIdentityWcdma.uarfcn,
                chre->CellInfo.wcdma.cellIdentityWcdma.uarfcn);

      EXPECT_EQ(chpp->CellInfo.wcdma.signalStrengthWcdma.signalStrength,
                chre->CellInfo.wcdma.signalStrengthWcdma.signalStrength);
      EXPECT_EQ(chpp->CellInfo.wcdma.signalStrengthWcdma.bitErrorRate,
                chre->CellInfo.wcdma.signalStrengthWcdma.bitErrorRate);
      break;

    case CHRE_WWAN_CELL_INFO_TYPE_TD_SCDMA:
      EXPECT_EQ(chpp->CellInfo.tdscdma.cellIdentityTdscdma.mcc,
                chre->CellInfo.tdscdma.cellIdentityTdscdma.mcc);
      EXPECT_EQ(chpp->CellInfo.tdscdma.cellIdentityTdscdma.mnc,
                chre->CellInfo.tdscdma.cellIdentityTdscdma.mnc);
      EXPECT_EQ(chpp->CellInfo.tdscdma.cellIdentityTdscdma.lac,
                chre->CellInfo.tdscdma.cellIdentityTdscdma.lac);
      EXPECT_EQ(chpp->CellInfo.tdscdma.cellIdentityTdscdma.cid,
                chre->CellInfo.tdscdma.cellIdentityTdscdma.cid);
      EXPECT_EQ(chpp->CellInfo.tdscdma.cellIdentityTdscdma.cpid,
                chre->CellInfo.tdscdma.cellIdentityTdscdma.cpid);

      EXPECT_EQ(chpp->CellInfo.tdscdma.signalStrengthTdscdma.rscp,
                chre->CellInfo.tdscdma.signalStrengthTdscdma.rscp);
      break;

    case CHRE_WWAN_CELL_INFO_TYPE_NR:
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.mcc, chre->CellInfo.nr.cellIdentityNr.mcc);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.mnc, chre->CellInfo.nr.cellIdentityNr.mnc);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.nci0, chre->CellInfo.nr.cellIdentityNr.nci0);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.nci1, chre->CellInfo.nr.cellIdentityNr.nci1);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.pci, chre->CellInfo.nr.cellIdentityNr.pci);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.tac, chre->CellInfo.nr.cellIdentityNr.tac);
      EXPECT_EQ(chpp->CellInfo.nr.cellIdentityNr.nrarfcn, chre->CellInfo.nr.cellIdentityNr.nrarfcn);

      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.ssRsrp, chre->CellInfo.nr.signalStrengthNr.ssRsrp);
      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.ssRsrq, chre->CellInfo.nr.signalStrengthNr.ssRsrq);
      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.ssSinr, chre->CellInfo.nr.signalStrengthNr.ssSinr);
      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.csiRsrp, chre->CellInfo.nr.signalStrengthNr.csiRsrp);
      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.csiRsrq, chre->CellInfo.nr.signalStrengthNr.csiRsrq);
      EXPECT_EQ(chpp->CellInfo.nr.signalStrengthNr.csiSinr, chre->CellInfo.nr.signalStrengthNr.csiSinr);
      break;

    default:
      ASSERT_TRUE(false);
  }
}

void compareExtCellInfo(const chreWwanExtCellInfo *chreExt,
                        const ChppWwanExtCellInfo *chppExt,
                        uint8_t cellInfoType) {
  if (cellInfoType == CHRE_WWAN_CELL_INFO_TYPE_NR) {
    EXPECT_EQ(chreExt->extCellInfo.nr.timingAdvanceMicros,
              chppExt->extCellInfo.nr.timingAdvanceMicros);
  } else {
    EXPECT_THAT(chreExt->extCellInfo.reserved,
                testing::ElementsAreArray(chppExt->extCellInfo.reserved));
  }
}

//! Test for correct handling of a malformed ChppWwanCellInfoResult (e.g. short
//! payload, invalid offset/length)
void testMalformedCellInfoResultDecoding(struct ChppWwanCellInfoResult *chpp,
                                         size_t inputSize);

void testSingleCellRoundTrip(const chreWwanCellInfoResult *chreInput) {
  ChppWwanCellInfoResultWithHeader *chppWithHeader = nullptr;
  size_t outputSize = 0;
  bool result =
      chppWwanCellInfoResultFromChre(chreInput, &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);

  size_t expectedSize =
      sizeof(ChppWwanCellInfoResultWithHeader) + sizeof(ChppWwanCellInfo);
  if (chreInput->extCellInfo != nullptr) {
    expectedSize += sizeof(ChppWwanExtCellInfo);
  }
  EXPECT_EQ(outputSize, expectedSize);

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  EXPECT_EQ(chpp->errorCode, chreInput->errorCode);
  EXPECT_EQ(chpp->cellInfoCount, chreInput->cellInfoCount);

  ChppWwanCellInfo *chppCell =
      (ChppWwanCellInfo *)((uint8_t *)chpp + chpp->cells.offset);
  compareCellInfo(&chreInput->cells[0], chppCell);

  // Mutate ignored header/payload fields to ensure decoding ignores them.
  chpp->version = 100;  // ignored
  chpp->reserved = 10;  // ignored
  chpp->cookie = -10;   // ignored

  size_t inputSize = outputSize - sizeof(struct ChppAppHeader);
  chreWwanCellInfoResult *chreOutput =
      chppWwanCellInfoResultToChre(chpp, inputSize);
  ASSERT_NE(chreOutput, nullptr);

  EXPECT_EQ(chreOutput->version, CHRE_WWAN_CELL_INFO_RESULT_VERSION);
  EXPECT_EQ(chreOutput->errorCode, chreInput->errorCode);
  EXPECT_EQ(chreOutput->cellInfoCount, chreInput->cellInfoCount);
  EXPECT_EQ(chreOutput->reserved, 0);
  EXPECT_EQ(chreOutput->cookie, nullptr);
  EXPECT_EQ(chreOutput->cells[0].reserved, 0);

  compareCellInfo(&chreOutput->cells[0], chppCell);

  if (chreInput->extCellInfo != nullptr) {
    ASSERT_NE(chreOutput->extCellInfo, nullptr);
    ChppWwanExtCellInfo *chppExtCell =
        (ChppWwanExtCellInfo *)((uint8_t *)chpp + chpp->extCellInfo.offset);
    compareExtCellInfo(&chreInput->extCellInfo[0], chppExtCell,
                       chreInput->cells[0].cellInfoType);
    compareExtCellInfo(&chreOutput->extCellInfo[0], chppExtCell,
                       chreInput->cells[0].cellInfoType);
  }

  testMalformedCellInfoResultDecoding(chpp, inputSize);

  chppFree(chppWithHeader);
  chppFree(chreOutput);
}

void testMalformedCellInfoResultDecoding(struct ChppWwanCellInfoResult *chpp,
                                         size_t inputSize) {
  chreWwanCellInfoResult *chreMalformed;

  inputSize--;
  chreMalformed = chppWwanCellInfoResultToChre(chpp, inputSize);
  EXPECT_EQ(chreMalformed, nullptr);
  inputSize++;

  if (chpp->extCellInfo.length > 0) {
    chpp->extCellInfo.offset++;
  } else {
    chpp->cells.offset++;
  }
  chreMalformed = chppWwanCellInfoResultToChre(chpp, inputSize);
  EXPECT_EQ(chreMalformed, nullptr);
  if (chpp->extCellInfo.length > 0) {
    chpp->extCellInfo.offset--;
  } else {
    chpp->cells.offset--;
  }

  chpp->cells.length++;
  chreMalformed = chppWwanCellInfoResultToChre(chpp, inputSize);
  EXPECT_EQ(chreMalformed, nullptr);
  chpp->cells.length--;

  chpp->cellInfoCount++;
  chreMalformed = chppWwanCellInfoResultToChre(chpp, inputSize);
  EXPECT_EQ(chreMalformed, nullptr);
  chpp->cellInfoCount--;

  chpp->cellInfoCount--;
  chreMalformed = chppWwanCellInfoResultToChre(chpp, inputSize);
  EXPECT_EQ(chreMalformed, nullptr);
  chpp->cellInfoCount++;
}

TEST(WwanConvert, EncodeErrorCode) {
  const chreWwanCellInfoResult chreResult = {
      .version = 200,  // ignored
      .errorCode = 2,
      .cellInfoCount = 0,
      .reserved = 3,         // ignored
      .cookie = (void *)-1,  // ignored
      .cells = nullptr,
  };

  ChppWwanCellInfoResultWithHeader *chppWithHeader = nullptr;
  size_t outputSize = 999;
  bool result =
      chppWwanCellInfoResultFromChre(&chreResult, &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);
  EXPECT_EQ(outputSize, sizeof(ChppWwanCellInfoResultWithHeader));

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  EXPECT_EQ(chpp->version, CHRE_WWAN_CELL_INFO_RESULT_VERSION);
  EXPECT_EQ(chpp->errorCode, chreResult.errorCode);
  EXPECT_EQ(chpp->cellInfoCount, chreResult.cellInfoCount);
  EXPECT_EQ(chpp->reserved, 0);
  EXPECT_EQ(chpp->cookie, 0u);
  EXPECT_EQ(chpp->cells.offset, 0);
  EXPECT_EQ(chpp->cells.length, 0);

  chppFree(chppWithHeader);
}

TEST(WwanConvert, DecodeErrorCode) {
  const ChppWwanCellInfoResult chpp = {
      .version = 200,  // ignored
      .errorCode = 2,
      .cellInfoCount = 0,
      .reserved = 3,  // ignored
      .cookie = 100,  // ignored
      .cells.offset = 0,
      .cells.length = 0,
  };

  size_t outputSize = sizeof(struct ChppWwanCellInfoResult);
  chreWwanCellInfoResult *chre =
      chppWwanCellInfoResultToChre(&chpp, outputSize);
  ASSERT_NE(chre, nullptr);

  EXPECT_EQ(chre->version, CHRE_WWAN_CELL_INFO_RESULT_VERSION);
  EXPECT_EQ(chre->errorCode, chpp.errorCode);
  EXPECT_EQ(chre->cellInfoCount, chpp.cellInfoCount);
  EXPECT_EQ(chre->reserved, 0);
  EXPECT_EQ(chre->cookie, (void *)0);

  // Handling of short payload
  chreWwanCellInfoResult *chreShort =
      chppWwanCellInfoResultToChre(&chpp, outputSize - 1);
  ASSERT_EQ(chreShort, nullptr);

  chppFree(chre);
}

TEST(WwanConvert, EncodeOneCell) {
  ChppWwanCellInfoResultWithHeader *chppWithHeader = nullptr;
  size_t outputSize = 999;
  bool result = chppWwanCellInfoResultFromChre(&kChreResultOneCell,
                                               &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);
  EXPECT_EQ(outputSize, sizeof(ChppWwanCellInfoResultWithHeader) +
                            sizeof(ChppWwanCellInfo));

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  EXPECT_EQ(chpp->errorCode, kChreResultOneCell.errorCode);
  EXPECT_EQ(chpp->cellInfoCount, kChreResultOneCell.cellInfoCount);
  EXPECT_EQ(chpp->cells.offset, sizeof(ChppWwanCellInfoResult));
  EXPECT_EQ(chpp->cells.length, sizeof(ChppWwanCellInfo));

  ChppWwanCellInfo *chppCell =
      (ChppWwanCellInfo *)((uint8_t *)chpp + chpp->cells.offset);
  EXPECT_EQ(chppCell->reserved, 0);
  compareCellInfo(&kChreCells[0], chppCell);

  chppFree(chppWithHeader);
}

TEST(WwanConvert, EncodeDecodeOneCell) {
  ChppWwanCellInfoResultWithHeader *chppWithHeader;
  size_t outputSize;
  bool result = chppWwanCellInfoResultFromChre(&kChreResultOneCell,
                                               &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  ChppWwanCellInfo *chppCell =
      (ChppWwanCellInfo *)((uint8_t *)chpp + chpp->cells.offset);

  chpp->version = 100;  // ignored
  chpp->reserved = 10;  // ignored
  chpp->cookie = -10;   // ignored

  size_t inputSize = outputSize - sizeof(struct ChppAppHeader);

  chreWwanCellInfoResult *chre = chppWwanCellInfoResultToChre(chpp, inputSize);
  ASSERT_NE(chre, nullptr);

  EXPECT_EQ(chre->version, CHRE_WWAN_CELL_INFO_RESULT_VERSION);
  EXPECT_EQ(chre->reserved, 0);
  EXPECT_EQ(chre->cookie, (void *)0);

  EXPECT_EQ(chre->errorCode, chpp->errorCode);
  EXPECT_EQ(chre->errorCode, kChreResultOneCell.errorCode);
  EXPECT_EQ(chre->cellInfoCount, chpp->cellInfoCount);
  EXPECT_EQ(chre->cellInfoCount, kChreResultOneCell.cellInfoCount);

  EXPECT_EQ(chre->cells[0].reserved, 0);
  compareCellInfo(&kChreCells[0], chppCell);
  compareCellInfo(&chre->cells[0], chppCell);

  testMalformedCellInfoResultDecoding(chpp, inputSize);

  chppFree(chppWithHeader);
  chppFree(chre);
}

TEST(WwanConvert, EncodeTwoCells) {
  ChppWwanCellInfoResultWithHeader *chppWithHeader = nullptr;
  size_t outputSize = 999;
  bool result = chppWwanCellInfoResultFromChre(&kChreResultTwoCell,
                                               &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);
  EXPECT_EQ(outputSize, sizeof(ChppWwanCellInfoResultWithHeader) +
                            2 * sizeof(ChppWwanCellInfo));

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  EXPECT_EQ(chpp->errorCode, kChreResultTwoCell.errorCode);
  EXPECT_EQ(chpp->cellInfoCount, kChreResultTwoCell.cellInfoCount);
  EXPECT_EQ(chpp->cells.offset, sizeof(ChppWwanCellInfoResult));
  EXPECT_EQ(chpp->cells.length, 2 * sizeof(ChppWwanCellInfo));

  ChppWwanCellInfo *chppCells =
      (ChppWwanCellInfo *)((uint8_t *)chpp + chpp->cells.offset);
  EXPECT_EQ(chppCells[0].reserved, 0);
  EXPECT_EQ(chppCells[1].reserved, 0);
  compareCellInfo(&kChreCells[0], &chppCells[0]);
  compareCellInfo(&kChreCells[1], &chppCells[1]);

  // Ensure unused bytes in the union are zeroed out
  uint8_t *pastEnd =
      (uint8_t *)&chppCells[1].CellInfo.wcdma.signalStrengthWcdma.bitErrorRate +
      sizeof(chppCells[1].CellInfo.wcdma.signalStrengthWcdma.bitErrorRate);
  size_t sizePastEnd = sizeof(chreWwanCellInfo::chreWwanCellInfoPerRat) -
                       sizeof(chreWwanCellInfoWcdma);
  uint8_t zeros[sizePastEnd];
  memset(zeros, 0, sizePastEnd);
  EXPECT_EQ(memcmp(pastEnd, zeros, sizeof(zeros)), 0);

  chppFree(chppWithHeader);
}

TEST(WwanConvert, EncodeDecodeTwoCells) {
  ChppWwanCellInfoResultWithHeader *chppWithHeader;
  size_t outputSize;
  bool result = chppWwanCellInfoResultFromChre(&kChreResultTwoCell,
                                               &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  ChppWwanCellInfo *chppCells =
      (ChppWwanCellInfo *)((uint8_t *)chpp + chpp->cells.offset);

  chpp->version = 100;  // ignored
  chpp->reserved = 10;  // ignored
  chpp->cookie = -10;   // ignored

  size_t inputSize = outputSize - sizeof(struct ChppAppHeader);

  chreWwanCellInfoResult *chre = chppWwanCellInfoResultToChre(chpp, inputSize);
  ASSERT_NE(chre, nullptr);

  EXPECT_EQ(chre->version, CHRE_WWAN_CELL_INFO_RESULT_VERSION);
  EXPECT_EQ(chre->reserved, 0);
  EXPECT_EQ(chre->cookie, (void *)0);

  EXPECT_EQ(chre->errorCode, chpp->errorCode);
  EXPECT_EQ(chpp->errorCode, kChreResultTwoCell.errorCode);
  EXPECT_EQ(chre->cellInfoCount, chpp->cellInfoCount);
  EXPECT_EQ(chpp->cellInfoCount, kChreResultTwoCell.cellInfoCount);

  EXPECT_EQ(chre->cells[0].reserved, 0);
  compareCellInfo(&kChreCells[0], &chppCells[0]);
  compareCellInfo(&chre->cells[0], &chppCells[0]);

  EXPECT_EQ(chre->cells[1].reserved, 0);
  compareCellInfo(&kChreCells[1], &chppCells[1]);
  compareCellInfo(&chre->cells[1], &chppCells[1]);

  testMalformedCellInfoResultDecoding(chpp, inputSize);

  chppFree(chppWithHeader);
  chppFree(chre);
}

TEST(WwanConvert, DecodeCellsLengthZeroValInfoCountNonZero) {
  const ChppWwanCellInfoResult chpp = {
      .version = CHRE_WWAN_CELL_INFO_RESULT_VERSION,
      .errorCode = 0,
      .cellInfoCount = 2,
      .reserved = 0,
      .cookie = 0,
      .cells.offset = 0,
      .cells.length = 0,
      .extCellInfo.offset = 0,
      .extCellInfo.length = 0,
  };

  size_t outputSize = sizeof(struct ChppWwanCellInfoResult);
  chreWwanCellInfoResult *chre =
      chppWwanCellInfoResultToChre(&chpp, outputSize);
  EXPECT_EQ(chre, nullptr);
}

TEST(WwanConvert, EncodeDecodeGsmCell) {
  testSingleCellRoundTrip(&kChreResultGsmCell);
}

TEST(WwanConvert, EncodeDecodeCdmaCell) {
  testSingleCellRoundTrip(&kChreResultCdmaCell);
}

TEST(WwanConvert, EncodeDecodeTdscdmaCell) {
  testSingleCellRoundTrip(&kChreResultTdscdmaCell);
}

TEST(WwanConvert, EncodeDecodeWcdmaCell) {
  testSingleCellRoundTrip(&kChreResultWcdmaSingleCell);
}

TEST(WwanConvert, EncodeDecodeLteCell) {
  testSingleCellRoundTrip(&kChreResultLteCell);
}

TEST(WwanConvert, EncodeDecodeNrCell) {
  testSingleCellRoundTrip(&kChreResultNrCell);
}

TEST(WwanConvert, EncodeDecodeLteExtCellInfoReservedZeroed) {
  const chreWwanExtCellInfo chreExtLteCell = {
      .extCellInfo =
          {
              .reserved = {0xDEADBEEF, 0xCAFEBABE},
          },
  };
  const chreWwanCellInfoResult chreResult = {
      .version = CHRE_WWAN_CELL_INFO_RESULT_VERSION,
      .errorCode = 0,
      .cellInfoCount = 1,
      .reserved = 0,
      .cookie = nullptr,
      .cells = &kChreCells[0],  // LTE cell
      .extCellInfo = &chreExtLteCell,
  };

  ChppWwanCellInfoResultWithHeader *chppWithHeader = nullptr;
  size_t outputSize = 0;
  bool result =
      chppWwanCellInfoResultFromChre(&chreResult, &chppWithHeader, &outputSize);
  ASSERT_TRUE(result);
  ASSERT_NE(chppWithHeader, nullptr);

  ChppWwanCellInfoResult *chpp = &chppWithHeader->payload;
  ChppWwanExtCellInfo *chppExtCell =
      (ChppWwanExtCellInfo *)((uint8_t *)chpp + chpp->extCellInfo.offset);

  EXPECT_EQ(chppExtCell[0].extCellInfo.reserved[0], 0u);
  EXPECT_EQ(chppExtCell[0].extCellInfo.reserved[1], 0u);

  size_t inputSize = outputSize - sizeof(struct ChppAppHeader);
  chreWwanCellInfoResult *chre = chppWwanCellInfoResultToChre(chpp, inputSize);
  ASSERT_NE(chre, nullptr);

  ASSERT_NE(chre->extCellInfo, nullptr);
  EXPECT_EQ(chre->extCellInfo[0].extCellInfo.reserved[0], 0u);
  EXPECT_EQ(chre->extCellInfo[0].extCellInfo.reserved[1], 0u);

  chppFree(chppWithHeader);
  chppFree(chre);
}

}  // namespace
