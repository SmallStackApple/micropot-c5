export const queryDefaults = {
  retry: (count: number, error: unknown) => count < 2 && (error as { status?: number }).status !== 401,
  refetchOnWindowFocus: false,
} as const;
