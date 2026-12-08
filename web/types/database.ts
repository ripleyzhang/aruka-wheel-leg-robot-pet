export type Json =
  | string
  | number
  | boolean
  | null
  | { [key: string]: Json | undefined }
  | Json[]

export type Database = {
  // Allows to automatically instantiate createClient with right options
  // instead of createClient<Database, { PostgrestVersion: 'XX' }>(URL, KEY)
  __InternalSupabase: {
    PostgrestVersion: "17.1"
  }
  public: {
    Tables: {
      reward_transactions: {
        Row: {
          amount: number
          created_at: string
          id: string
          reward_id: string | null
          task_id: string | null
          transaction_type: Database["public"]["Enums"]["reward_transaction_type"]
        }
        Insert: {
          amount: number
          created_at?: string
          id?: string
          reward_id?: string | null
          task_id?: string | null
          transaction_type: Database["public"]["Enums"]["reward_transaction_type"]
        }
        Update: {
          amount?: number
          created_at?: string
          id?: string
          reward_id?: string | null
          task_id?: string | null
          transaction_type?: Database["public"]["Enums"]["reward_transaction_type"]
        }
        Relationships: [
          {
            foreignKeyName: "reward_transactions_reward_id_fkey"
            columns: ["reward_id"]
            isOneToOne: false
            referencedRelation: "rewards"
            referencedColumns: ["id"]
          },
          {
            foreignKeyName: "reward_transactions_task_id_fkey"
            columns: ["task_id"]
            isOneToOne: false
            referencedRelation: "tasks"
            referencedColumns: ["id"]
          },
        ]
      }
      rewards: {
        Row: {
          created_at: string
          deleted_at: string | null
          id: string
          points_cost: number
          redeemed_at: string | null
          sort_order: number
          status: Database["public"]["Enums"]["reward_status"]
          title: string
          updated_at: string
        }
        Insert: {
          created_at?: string
          deleted_at?: string | null
          id?: string
          points_cost: number
          redeemed_at?: string | null
          sort_order: number
          status?: Database["public"]["Enums"]["reward_status"]
          title: string
          updated_at?: string
        }
        Update: {
          created_at?: string
          deleted_at?: string | null
          id?: string
          points_cost?: number
          redeemed_at?: string | null
          sort_order?: number
          status?: Database["public"]["Enums"]["reward_status"]
          title?: string
          updated_at?: string
        }
        Relationships: []
      }
      robot_commands: {
        Row: {
          acknowledged_at: string | null
          command_type: string
          created_at: string
          device_id: string
          executed_at: string | null
          expires_at: string | null
          id: string
          idempotency_key: string | null
          playback_granted_at: string | null
          payload: Json
          result: Json | null
          status: Database["public"]["Enums"]["robot_command_status"]
        }
        Insert: {
          acknowledged_at?: string | null
          command_type: string
          created_at?: string
          device_id: string
          executed_at?: string | null
          expires_at?: string | null
          id?: string
          idempotency_key?: string | null
          playback_granted_at?: string | null
          payload?: Json
          result?: Json | null
          status?: Database["public"]["Enums"]["robot_command_status"]
        }
        Update: {
          acknowledged_at?: string | null
          command_type?: string
          created_at?: string
          device_id?: string
          executed_at?: string | null
          expires_at?: string | null
          id?: string
          idempotency_key?: string | null
          playback_granted_at?: string | null
          payload?: Json
          result?: Json | null
          status?: Database["public"]["Enums"]["robot_command_status"]
        }
        Relationships: [
          {
            foreignKeyName: "robot_commands_device_id_fkey"
            columns: ["device_id"]
            isOneToOne: false
            referencedRelation: "robot_devices"
            referencedColumns: ["id"]
          },
        ]
      }
      robot_devices: {
        Row: {
          created_at: string
          device_name: string
          device_token_hash: string | null
          id: string
          last_seen_at: string | null
          monitor_received_at: string | null
          monitor_snapshot: Json | null
          revoked_at: string | null
        }
        Insert: {
          created_at?: string
          device_name: string
          device_token_hash?: string | null
          id?: string
          last_seen_at?: string | null
          monitor_received_at?: string | null
          monitor_snapshot?: Json | null
          revoked_at?: string | null
        }
        Update: {
          created_at?: string
          device_name?: string
          device_token_hash?: string | null
          id?: string
          last_seen_at?: string | null
          monitor_received_at?: string | null
          monitor_snapshot?: Json | null
          revoked_at?: string | null
        }
        Relationships: []
      }
      robot_events: {
        Row: {
          client_event_id: string | null
          device_id: string
          event_type: string
          id: string
          level: Database["public"]["Enums"]["robot_log_level"]
          message: string
          metadata: Json | null
          module: string
          received_at: string
          timestamp: string
        }
        Insert: {
          client_event_id?: string | null
          device_id: string
          event_type: string
          id?: string
          level: Database["public"]["Enums"]["robot_log_level"]
          message: string
          metadata?: Json | null
          module: string
          received_at?: string
          timestamp: string
        }
        Update: {
          client_event_id?: string | null
          device_id?: string
          event_type?: string
          id?: string
          level?: Database["public"]["Enums"]["robot_log_level"]
          message?: string
          metadata?: Json | null
          module?: string
          received_at?: string
          timestamp?: string
        }
        Relationships: [
          {
            foreignKeyName: "robot_events_device_id_fkey"
            columns: ["device_id"]
            isOneToOne: false
            referencedRelation: "robot_devices"
            referencedColumns: ["id"]
          },
        ]
      }
      voice_redemption_requests: {
        Row: { device_id: string; operation_id: string; response: Json }
        Insert: { device_id: string; operation_id: string; response: Json }
        Update: { device_id?: string; operation_id?: string; response?: Json }
        Relationships: [
          {
            foreignKeyName: "voice_redemption_requests_device_id_fkey"
            columns: ["device_id"]
            isOneToOne: false
            referencedRelation: "robot_devices"
            referencedColumns: ["id"]
          },
        ]
      }
      robot_telemetry: {
        Row: {
          device_id: string
          distance_mm: number | null
          humidity_percent: number | null
          id: number
          received_at: string
          recorded_at: string
          temperature_c: number | null
          wifi_ip: unknown
        }
        Insert: {
          device_id: string
          distance_mm?: number | null
          humidity_percent?: number | null
          id?: never
          received_at?: string
          recorded_at: string
          temperature_c?: number | null
          wifi_ip?: unknown
        }
        Update: {
          device_id?: string
          distance_mm?: number | null
          humidity_percent?: number | null
          id?: never
          received_at?: string
          recorded_at?: string
          temperature_c?: number | null
          wifi_ip?: unknown
        }
        Relationships: [
          {
            foreignKeyName: "robot_telemetry_device_id_fkey"
            columns: ["device_id"]
            isOneToOne: false
            referencedRelation: "robot_devices"
            referencedColumns: ["id"]
          },
        ]
      }
      task_reminders: {
        Row: {
          command_id: string | null
          created_at: string
          delivered_at: string | null
          device_id: string
          id: string
          scheduled_at: string
          status: Database["public"]["Enums"]["task_reminder_status"]
          task_id: string
        }
        Insert: {
          command_id?: string | null
          created_at?: string
          delivered_at?: string | null
          device_id: string
          id?: string
          scheduled_at: string
          status?: Database["public"]["Enums"]["task_reminder_status"]
          task_id: string
        }
        Update: {
          command_id?: string | null
          created_at?: string
          delivered_at?: string | null
          device_id?: string
          id?: string
          scheduled_at?: string
          status?: Database["public"]["Enums"]["task_reminder_status"]
          task_id?: string
        }
        Relationships: [
          {
            foreignKeyName: "reminder_command_same_device"
            columns: ["command_id", "device_id"]
            isOneToOne: false
            referencedRelation: "robot_commands"
            referencedColumns: ["id", "device_id"]
          },
          {
            foreignKeyName: "task_reminders_device_id_fkey"
            columns: ["device_id"]
            isOneToOne: false
            referencedRelation: "robot_devices"
            referencedColumns: ["id"]
          },
          {
            foreignKeyName: "task_reminders_task_id_fkey"
            columns: ["task_id"]
            isOneToOne: false
            referencedRelation: "tasks"
            referencedColumns: ["id"]
          },
        ]
      }
      tasks: {
        Row: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at: string | null
          created_at: string
          deleted_at: string | null
          due_date: string | null
          id: string
          reminder_time: string | null
          reward_points: number
          scheduled_date: string | null
          sort_order: number
          status: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at: string
        }
        Insert: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at?: string | null
          created_at?: string
          deleted_at?: string | null
          due_date?: string | null
          id?: string
          reminder_time?: string | null
          reward_points?: number
          scheduled_date?: string | null
          sort_order: number
          status?: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at?: string
        }
        Update: {
          category?: Database["public"]["Enums"]["task_category"]
          completed_at?: string | null
          created_at?: string
          deleted_at?: string | null
          due_date?: string | null
          id?: string
          reminder_time?: string | null
          reward_points?: number
          scheduled_date?: string | null
          sort_order?: number
          status?: Database["public"]["Enums"]["task_status"]
          title?: string
          updated_at?: string
        }
        Relationships: []
      }
    }
    Views: {
      [_ in never]: never
    }
    Functions: {
      ack_robot_command: {
        Args: { p_command_id: string; p_device_id: string }
        Returns: {
          acknowledged_at: string | null
          command_type: string
          created_at: string
          device_id: string
          executed_at: string | null
          expires_at: string | null
          id: string
          idempotency_key: string | null
          payload: Json
          result: Json | null
          status: Database["public"]["Enums"]["robot_command_status"]
        }
        SetofOptions: {
          from: "*"
          to: "robot_commands"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      complete_task: { Args: { task_id: string }; Returns: Json }
      complete_task_with_feedback: {
        Args: { p_task_id: string }
        Returns: Json
      }
      create_reward: {
        Args: { p_points_cost: number; p_title: string }
        Returns: {
          created_at: string
          deleted_at: string | null
          id: string
          points_cost: number
          redeemed_at: string | null
          sort_order: number
          status: Database["public"]["Enums"]["reward_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "rewards"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      create_task: {
        Args: {
          p_category: Database["public"]["Enums"]["task_category"]
          p_due_date: string
          p_reminder_time: string
          p_reward_points: number
          p_scheduled_date: string
          p_title: string
        }
        Returns: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at: string | null
          created_at: string
          deleted_at: string | null
          due_date: string | null
          id: string
          reminder_time: string | null
          reward_points: number
          scheduled_date: string | null
          sort_order: number
          status: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "tasks"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      delete_reward: { Args: { p_id: string }; Returns: boolean }
      delete_task: { Args: { p_id: string }; Returns: boolean }
      finish_robot_command: {
        Args: {
          p_command_id: string
          p_device_id: string
          p_result: Json
          p_status: Database["public"]["Enums"]["robot_command_status"]
        }
        Returns: {
          acknowledged_at: string | null
          command_type: string
          created_at: string
          device_id: string
          executed_at: string | null
          expires_at: string | null
          id: string
          idempotency_key: string | null
          payload: Json
          result: Json | null
          status: Database["public"]["Enums"]["robot_command_status"]
        }
        SetofOptions: {
          from: "*"
          to: "robot_commands"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      get_points_balance: { Args: never; Returns: number }
      grant_reminder_playback: { Args: { p_device_id: string; p_command_id: string }; Returns: boolean }
      materialize_due_reminders: {
        Args: { p_device_id: string }
        Returns: {
          acknowledged_at: string | null
          command_type: string
          created_at: string
          device_id: string
          executed_at: string | null
          expires_at: string | null
          id: string
          idempotency_key: string | null
          payload: Json
          result: Json | null
          status: Database["public"]["Enums"]["robot_command_status"]
        }[]
        SetofOptions: {
          from: "*"
          to: "robot_commands"
          isOneToOne: false
          isSetofReturn: true
        }
      }
      voice_redeem_first: {
        Args: { p_device_id: string; p_operation_id: string }
        Returns: Json
      }
      reorder_rewards: { Args: { p_expected_ids: string[]; p_ordered_ids: string[] }; Returns: boolean }
      redeem_reward: { Args: { reward_id: string }; Returns: Json }
      redeem_reward_with_feedback: {
        Args: { p_reward_id: string }
        Returns: Json
      }
      reorder_tasks: {
        Args: {
          p_before_id: string
          p_expected_source_ids: string[]
          p_expected_target_ids: string[]
          p_target_category: Database["public"]["Enums"]["task_category"]
          p_task_id: string
        }
        Returns: boolean
      }
      start_task: {
        Args: { task_id: string }
        Returns: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at: string | null
          created_at: string
          deleted_at: string | null
          due_date: string | null
          id: string
          reminder_time: string | null
          reward_points: number
          scheduled_date: string | null
          sort_order: number
          status: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "tasks"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      start_task_with_feedback: {
        Args: { p_task_id: string }
        Returns: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at: string | null
          created_at: string
          deleted_at: string | null
          due_date: string | null
          id: string
          reminder_time: string | null
          reward_points: number
          scheduled_date: string | null
          sort_order: number
          status: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "tasks"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      update_reward: {
        Args: { p_id: string; p_points_cost: number; p_title: string }
        Returns: {
          created_at: string
          deleted_at: string | null
          id: string
          points_cost: number
          redeemed_at: string | null
          sort_order: number
          status: Database["public"]["Enums"]["reward_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "rewards"
          isOneToOne: true
          isSetofReturn: false
        }
      }
      update_task: {
        Args: {
          p_category: Database["public"]["Enums"]["task_category"]
          p_due_date: string
          p_id: string
          p_reminder_time: string
          p_reward_points: number
          p_scheduled_date: string
          p_title: string
        }
        Returns: {
          category: Database["public"]["Enums"]["task_category"]
          completed_at: string | null
          created_at: string
          deleted_at: string | null
          due_date: string | null
          id: string
          reminder_time: string | null
          reward_points: number
          scheduled_date: string | null
          sort_order: number
          status: Database["public"]["Enums"]["task_status"]
          title: string
          updated_at: string
        }
        SetofOptions: {
          from: "*"
          to: "tasks"
          isOneToOne: true
          isSetofReturn: false
        }
      }
    }
    Enums: {
      reward_status: "available" | "redeemed"
      reward_transaction_type: "task_completed" | "reward_redeemed"
      robot_command_status:
        | "pending"
        | "acknowledged"
        | "executed"
        | "failed"
        | "expired"
        | "cancelled"
      robot_log_level: "DEBUG" | "INFO" | "WARN" | "ERROR"
      task_category: "coursework" | "work" | "daily_life"
      task_reminder_status:
        | "pending"
        | "dispatched"
        | "delivered"
        | "failed"
        | "expired"
        | "cancelled"
      task_status: "pending" | "in_progress" | "completed"
    }
    CompositeTypes: {
      [_ in never]: never
    }
  }
}

type DatabaseWithoutInternals = Omit<Database, "__InternalSupabase">

type DefaultSchema = DatabaseWithoutInternals[Extract<keyof Database, "public">]

export type Tables<
  DefaultSchemaTableNameOrOptions extends
    | keyof (DefaultSchema["Tables"] & DefaultSchema["Views"])
    | { schema: keyof DatabaseWithoutInternals },
  TableName extends (DefaultSchemaTableNameOrOptions extends {
    schema: keyof DatabaseWithoutInternals
  }
    ? keyof (DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"] &
        DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Views"])
    : never) = never,
> = DefaultSchemaTableNameOrOptions extends {
  schema: keyof DatabaseWithoutInternals
}
  ? (DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"] &
      DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Views"])[TableName] extends {
      Row: infer R
    }
    ? R
    : never
  : DefaultSchemaTableNameOrOptions extends keyof (DefaultSchema["Tables"] &
        DefaultSchema["Views"])
    ? (DefaultSchema["Tables"] &
        DefaultSchema["Views"])[DefaultSchemaTableNameOrOptions] extends {
        Row: infer R
      }
      ? R
      : never
    : never

export type TablesInsert<
  DefaultSchemaTableNameOrOptions extends
    | keyof DefaultSchema["Tables"]
    | { schema: keyof DatabaseWithoutInternals },
  TableName extends (DefaultSchemaTableNameOrOptions extends {
    schema: keyof DatabaseWithoutInternals
  }
    ? keyof DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"]
    : never) = never,
> = DefaultSchemaTableNameOrOptions extends {
  schema: keyof DatabaseWithoutInternals
}
  ? DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"][TableName] extends {
      Insert: infer I
    }
    ? I
    : never
  : DefaultSchemaTableNameOrOptions extends keyof DefaultSchema["Tables"]
    ? DefaultSchema["Tables"][DefaultSchemaTableNameOrOptions] extends {
        Insert: infer I
      }
      ? I
      : never
    : never

export type TablesUpdate<
  DefaultSchemaTableNameOrOptions extends
    | keyof DefaultSchema["Tables"]
    | { schema: keyof DatabaseWithoutInternals },
  TableName extends (DefaultSchemaTableNameOrOptions extends {
    schema: keyof DatabaseWithoutInternals
  }
    ? keyof DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"]
    : never) = never,
> = DefaultSchemaTableNameOrOptions extends {
  schema: keyof DatabaseWithoutInternals
}
  ? DatabaseWithoutInternals[DefaultSchemaTableNameOrOptions["schema"]]["Tables"][TableName] extends {
      Update: infer U
    }
    ? U
    : never
  : DefaultSchemaTableNameOrOptions extends keyof DefaultSchema["Tables"]
    ? DefaultSchema["Tables"][DefaultSchemaTableNameOrOptions] extends {
        Update: infer U
      }
      ? U
      : never
    : never

export type Enums<
  DefaultSchemaEnumNameOrOptions extends
    | keyof DefaultSchema["Enums"]
    | { schema: keyof DatabaseWithoutInternals },
  EnumName extends (DefaultSchemaEnumNameOrOptions extends {
    schema: keyof DatabaseWithoutInternals
  }
    ? keyof DatabaseWithoutInternals[DefaultSchemaEnumNameOrOptions["schema"]]["Enums"]
    : never) = never,
> = DefaultSchemaEnumNameOrOptions extends {
  schema: keyof DatabaseWithoutInternals
}
  ? DatabaseWithoutInternals[DefaultSchemaEnumNameOrOptions["schema"]]["Enums"][EnumName]
  : DefaultSchemaEnumNameOrOptions extends keyof DefaultSchema["Enums"]
    ? DefaultSchema["Enums"][DefaultSchemaEnumNameOrOptions]
    : never

export type CompositeTypes<
  PublicCompositeTypeNameOrOptions extends
    | keyof DefaultSchema["CompositeTypes"]
    | { schema: keyof DatabaseWithoutInternals },
  CompositeTypeName extends (PublicCompositeTypeNameOrOptions extends {
    schema: keyof DatabaseWithoutInternals
  }
    ? keyof DatabaseWithoutInternals[PublicCompositeTypeNameOrOptions["schema"]]["CompositeTypes"]
    : never) = never,
> = PublicCompositeTypeNameOrOptions extends {
  schema: keyof DatabaseWithoutInternals
}
  ? DatabaseWithoutInternals[PublicCompositeTypeNameOrOptions["schema"]]["CompositeTypes"][CompositeTypeName]
  : PublicCompositeTypeNameOrOptions extends keyof DefaultSchema["CompositeTypes"]
    ? DefaultSchema["CompositeTypes"][PublicCompositeTypeNameOrOptions]
    : never

export const Constants = {
  public: {
    Enums: {
      reward_status: ["available", "redeemed"],
      reward_transaction_type: ["task_completed", "reward_redeemed"],
      robot_command_status: [
        "pending",
        "acknowledged",
        "executed",
        "failed",
        "expired",
        "cancelled",
      ],
      robot_log_level: ["DEBUG", "INFO", "WARN", "ERROR"],
      task_category: ["coursework", "work", "daily_life"],
      task_reminder_status: [
        "pending",
        "dispatched",
        "delivered",
        "failed",
        "expired",
        "cancelled",
      ],
      task_status: ["pending", "in_progress", "completed"],
    },
  },
} as const
