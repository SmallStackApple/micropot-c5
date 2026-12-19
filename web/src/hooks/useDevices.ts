import { useQuery } from "@tanstack/react-query";
import { api } from "../lib/api";

export function useStateQuery(enabled = true) {
  return useQuery({
    queryKey: ["state"],
    queryFn: api.state,
    enabled,
    refetchInterval: query => document.hidden ? false : (query.state.data?.poll_interval ?? 2) * 1000,
    refetchIntervalInBackground: false,
    staleTime: 1500,
    retry: (count, error) => count < 2 && (error as { status?: number }).status !== 401,
  });
}

export function useDevice(name: string | undefined) {
  const state = useStateQuery();
  const device = state.data?.devices.find((item) => item.name === name);
  return { ...state, device };
}
