/** Read-only GET /v1/battery. Source is a selected electrical path, not a USB charger type. */
export type BatterySource = 'unknown' | 'battery' | 'data' | 'power' | 'both';
export type PowerLimitReason = 'none' | 'startup' | 'battery-only' | 'data-only' | 'unknown' | 'sag' |
  'critical-battery' | 'low-battery' | 'hot' | 'cold' | 'warm' | 'charger-fault' | 'sensor-fault';
export interface BatteryStatus {
  present: boolean; // Charger IC identified, not proof a battery pack is installed.
  cellState?: 'unknown' | 'present' | 'absent';
  fresh: boolean;
  reason: string;
  mode?: 'high-power';
  targetChargeMa?: number;
  source?: BatterySource;
  brightnessCap?: number;
  requestedBrightness?: number;
  effectiveBrightness?: number;
  limitReason?: PowerLimitReason;
  batteryPercent?: number;
  estimateMethod?: 'terminal-voltage';
  temperatureVerified?: boolean;
  batteryTemperatureC?: number; // Only present with verified cell probe and fresh TS.
  ntcEstimatedC?: number; // Unverified 10k B3950 probe estimate, display only.
  ntcStatus?: 'normal' | 'cool' | 'warm' | 'cold' | 'hot' | 'invalid';
  thermalRegulation?: boolean;
  voltageLimited?: boolean;
  powerRestricted?: boolean;
  safetyAlert?: boolean;
  directSupply?: boolean;
  usbConfigured?: boolean;
  ageMs?: number;
  powerConnected?: boolean; // POWER input valid, not DATA alone.
  charging?: boolean;
  chargeComplete?: boolean;
  batteryMv?: number;
  tsCode?: number;
  fault?: number;
  latchedFault?: number;
  inputLimitMa?: number;
  chargeLimitMa?: number;
  qualifiedInputBudgetMa?: number;
  inputLimited?: boolean;
  inputMv?: number;
  inputMa?: number;
  inputMw?: number; // Charging branch only; excludes direct system supply.
  chargeMa?: number;
  chargeMw?: number;
}
