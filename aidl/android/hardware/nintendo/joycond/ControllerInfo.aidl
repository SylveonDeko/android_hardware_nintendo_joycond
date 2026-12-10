/*
 * Copyright (C) 2026 SylveonDeko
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

package android.hardware.nintendo.joycond;

/** One physical controller as joycond sees it. */
@VintfStability
parcelable ControllerInfo {
    /** Bluetooth address, empty when unknown. */
    String mac;
    /** 0 Pro Controller, 1 SNES, 2 left Joy-Con, 3 right Joy-Con, 4 Switch Lite, 5 unknown. */
    int model;
    /** Player slot starting at 1, or 0 while waiting for a partner. */
    int player;
    boolean serial;
    boolean connected;
    /** Address of the other half of a Joy-Con pair, empty for a single controller. */
    String partnerMac;
}
